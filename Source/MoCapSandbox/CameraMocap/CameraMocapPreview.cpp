#include "CameraMocapPreview.h"
#include "CameraBodyCapture.h"
#include "AnimationRuntime.h"
#include "Studio/StudioMetaHuman.h"

#include "Components/PoseableMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Features/IModularFeatures.h"
#include "HAL/IConsoleManager.h"
#include "ILiveLinkClient.h"
#include "ILiveLinkSource.h"
#include "IPAddress.h"
#include "Misc/CommandLine.h"
#include "Roles/LiveLinkAnimationRole.h"
#include "Roles/LiveLinkAnimationTypes.h"
#include "SocketSubsystem.h"
#include "Sockets.h"
#include "TimerManager.h"
#include "UObject/ConstructorHelpers.h"

DEFINE_LOG_CATEGORY_STATIC(LogCameraMocap, Log, All);

namespace
{
	constexpr int32 Port = 54321;
	constexpr int32 HeaderBytes = 20;
	constexpr int32 PoseBytes = HeaderBytes + 33 * 4 * sizeof(float);
	constexpr double StaleSeconds = 0.45;
	constexpr float MinVisibility = 0.5f;
	const FName TrackedKey(TEXT("MocapTracked"));
	const FName SequenceKey(TEXT("MocapSequence"));
	const FName CaptureKey(TEXT("MocapCaptureMicros"));
	const FName ClearanceKey(TEXT("MocapFloorClearanceCm"));
	const FName GenerationKey(TEXT("MocapGeneration"));

	const TArray<FName>& LandmarkProperties()
	{
		static const TArray<FName> Names = [] {
			TArray<FName> Result;
			for (int32 I = 0; I < 33; ++I)
				for (const TCHAR* Channel : {TEXT("X"), TEXT("Y"), TEXT("Z"), TEXT("Visibility")})
					Result.Emplace(*FString::Printf(TEXT("Landmark%02d_%s"), I, Channel));
			return Result;
		}();
		return Names;
	}

	// The MCP1 wire format is little-endian. Windows builds use little-endian floats.
	template<typename T>
	T ReadValue(const uint8* Bytes)
	{
		static_assert(PLATFORM_LITTLE_ENDIAN, "MCP1 needs little-endian decoding");
		T Value;
		FMemory::Memcpy(&Value, Bytes, sizeof(Value));
		return Value;
	}

	ILiveLinkClient* GetLiveClient()
	{
		auto& Features = IModularFeatures::Get();
		return Features.IsModularFeatureAvailable(ILiveLinkClient::ModularFeatureName)
			? &Features.GetModularFeature<ILiveLinkClient>(ILiveLinkClient::ModularFeatureName) : nullptr;
	}

	ACameraMocapPreview* FindPreview(UWorld* World)
	{
		if (!World || !World->IsGameWorld()) return nullptr;
		for (TActorIterator<ACameraMocapPreview> It(World); It; ++It) return *It;
		return nullptr;
	}

	void StartPreview(const TArray<FString>& Args, UWorld* World)
	{
		if (!World || !World->IsGameWorld()) return;
		if (ACameraMocapPreview* Existing = FindPreview(World))
		{
			if (!Args.IsEmpty())
				UE_LOG(LogCameraMocap, Display, TEXT("The preview is already running. Run mocap.Stop before selecting a different input."));
			Existing->ReportStatus();
			return;
		}

		FVector Location = FVector::ZeroVector;
		FVector Facing = -FVector::ForwardVector;
		for (TActorIterator<AActor> It(World); It; ++It)
		{
			if (It->ActorHasTag(TEXT("MocapStage")))
			{
				Location = It->GetActorLocation();
				Facing = It->GetActorForwardVector();
				break;
			}
		}
		FString MeshPath;
		if (!Args.IsEmpty()) MeshPath = Args[0];
		else FParse::Value(FCommandLine::Get(), TEXT("MocapMesh="), MeshPath);
		if (MeshPath.Equals(TEXT("metahuman"), ESearchCase::IgnoreCase))
			MeshPath = TEXT("/MetaHumanCharacter/Body/IdentityTemplate/SKM_Body.SKM_Body");
		else if (MeshPath.Equals(TEXT("manny"), ESearchCase::IgnoreCase))
			MeshPath.Reset();
		USkeletalMesh* Override = nullptr;
		if (!MeshPath.IsEmpty())
		{
			Override = LoadObject<USkeletalMesh>(nullptr, *MeshPath);
			if (!Override)
			{
				UE_LOG(LogCameraMocap, Error, TEXT("Could not load skeletal mesh %s. For the identity body enable MetaHumanCharacter."), *MeshPath);
				return;
			}
		}
		const FTransform SpawnTransform(FQuat::Identity, Location);
		if (ACameraMocapPreview* Preview = World->SpawnActorDeferred<ACameraMocapPreview>(
			ACameraMocapPreview::StaticClass(), SpawnTransform))
		{
			FString Input = TEXT("camera:0");
			FString Subject = TEXT("CameraBody");
			if (Args.IsValidIndex(1)) Input = Args[1];
			else FParse::Value(FCommandLine::Get(), TEXT("MocapInput="), Input);
			if (Args.IsValidIndex(2)) Subject = Args[2];
			else FParse::Value(FCommandLine::Get(), TEXT("MocapSubject="), Subject);
			Preview->SetInput(Input, FName(*Subject));
			if (Override) Preview->SetBodyMesh(Override);
			Preview->FinishSpawning(SpawnTransform);
			Preview->FaceDirection(Facing);
		}
	}

	FAutoConsoleCommandWithWorldAndArgs StartCommand(TEXT("mocap.Start"), TEXT("mocap.Start [manny|metahuman|mesh] [camera:0|video:path|udp|subject:name] [subject name]"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&StartPreview));
	FAutoConsoleCommandWithWorld StopCommand(TEXT("mocap.Stop"), TEXT("Remove the camera body preview."),
		FConsoleCommandWithWorldDelegate::CreateLambda([](UWorld* World)
		{
			if (auto* Preview = FindPreview(World)) Preview->Destroy();
		}));
	FAutoConsoleCommandWithWorld StatusCommand(TEXT("mocap.Status"), TEXT("Log receiver and solved-pose statistics."),
		FConsoleCommandWithWorldDelegate::CreateLambda([](UWorld* World)
		{
			if (auto* Preview = FindPreview(World)) Preview->ReportStatus();
			else UE_LOG(LogCameraMocap, Display, TEXT("No preview in this world. Run mocap.Start during play."));
		}));
}

class FCameraMocapLiveSource final : public ILiveLinkSource
{
public:
	TAtomic<bool> bAttached{false};
	FGuid Guid;
	virtual void ReceiveClient(ILiveLinkClient* InClient, FGuid InGuid) override { bAttached.Store(InClient != nullptr); }
	virtual bool IsSourceStillValid() const override { return bAttached.Load(); }
	virtual bool RequestSourceShutdown() override { bAttached.Store(false); return true; }
	virtual FText GetSourceType() const override { return FText::FromString(TEXT("Camera Body")); }
	virtual FText GetSourceMachineName() const override { return FText::FromString(TEXT("Local camera")); }
	TAtomic<bool> bTracked{false};
	virtual FText GetSourceStatus() const override { return FText::FromString(bTracked.Load() ? TEXT("Tracking") : TEXT("Waiting for pose")); }
};

void UCameraMocapWorldSubsystem::OnWorldBeginPlay(UWorld& World)
{
	Super::OnWorldBeginPlay(World);
	if (World.IsGameWorld() && World.GetNetMode() != NM_DedicatedServer &&
		FParse::Param(FCommandLine::Get(), TEXT("MocapPreview")))
	{
		World.GetTimerManager().SetTimerForNextTick(FTimerDelegate::CreateWeakLambda(this, [this]()
		{
			StartPreview({}, GetWorld());
		}));
	}
}

ACameraMocapPreview::ACameraMocapPreview()
{
	PrimaryActorTick.bCanEverTick = true;
	Body = CreateDefaultSubobject<UPoseableMeshComponent>(TEXT("Pose"));
	SetRootComponent(Body);
	Body->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	static ConstructorHelpers::FObjectFinder<USkeletalMesh> Manny(
		TEXT("/Game/Characters/Mannequins/Meshes/SKM_Manny_Simple.SKM_Manny_Simple"));
	BodyMesh = Manny.Object;
}

void ACameraMocapPreview::BeginPlay()
{
	Super::BeginPlay();
	if (!BodyMesh)
	{
		UE_LOG(LogCameraMocap, Error, TEXT("No skeletal body mesh assigned."));
		return;
	}
	Body->SetSkinnedAssetAndUpdate(BodyMesh);
	const FReferenceSkeleton& Rig = BodyMesh->GetRefSkeleton();
	BindComponent = Rig.GetRefBonePose();
	SolvedLocal = BindComponent;
	for (int32 I = 1; I < BindComponent.Num(); ++I)
	{
		BindComponent[I] *= BindComponent[Rig.GetParentIndex(I)];
	}
	SolvedComponent = BindComponent;
	const int32 L = Rig.FindBoneIndex(TEXT("upperarm_l"));
	const int32 R = Rig.FindBoneIndex(TEXT("upperarm_r"));
	const int32 Neck = Rig.FindBoneIndex(TEXT("neck_01"));
	Pelvis = Rig.FindBoneIndex(TEXT("pelvis"));
	for (FName Name : {FName(TEXT("foot_l")), FName(TEXT("foot_r")), FName(TEXT("ball_l")), FName(TEXT("ball_r"))})
	{
		const int32 Bone = Rig.FindBoneIndex(Name);
		if (Bone == INDEX_NONE) continue;
		const FTransform& Rest = BindComponent[Bone];
		const FVector Sole(Rest.GetLocation().X, Rest.GetLocation().Y, 0.);
		SupportPoints.Add({Bone, Rest.InverseTransformPosition(Sole), INDEX_NONE, 0.});
	}
	const auto AddSupport = [&](FName Name, int32 Landmark, double Radius)
	{
		const int32 Bone = Rig.FindBoneIndex(Name);
		if (Bone != INDEX_NONE) SupportPoints.Add({Bone, FVector::ZeroVector, Landmark, Radius});
	};
	AddSupport(TEXT("index_01_l"), 19, 1.5);
	AddSupport(TEXT("index_01_r"), 20, 1.5);
	AddSupport(TEXT("calf_l"), 25, 4.);
	AddSupport(TEXT("calf_r"), 26, 4.);
	if (L == INDEX_NONE || R == INDEX_NONE || Neck == INDEX_NONE || Pelvis == INDEX_NONE)
	{
		UE_LOG(LogCameraMocap, Error, TEXT("Body mesh needs Manny-compatible body bone names."));
		return;
	}
	BodyUp = (BindComponent[Neck].GetLocation() - BindComponent[Pelvis].GetLocation()).GetSafeNormal();
	CameraRight = (BindComponent[L].GetLocation() - BindComponent[R].GetLocation()).GetSafeNormal();
	BodyForward = FVector::CrossProduct(BodyUp, CameraRight).GetSafeNormal();
	BodyUp = FVector::CrossProduct(CameraRight, BodyForward).GetSafeNormal();
	for (TActorIterator<AStudioMetaHuman> It(GetWorld()); It; ++It)
	{
		if (!It->IsHidden() && It->GetNavAgentLocation().Equals(GetActorLocation(), 1.0))
		{
			StudioCharacter = *It;
			bStudioCharacterCollision = It->GetActorEnableCollision();
			It->SetActorEnableCollision(false);
			if (It->FollowCapturePose(Body))
				Body->SetVisibility(false);
			else
				It->SetActorHiddenInGame(true);
			break;
		}
	}
	StartInput();
}

void ACameraMocapPreview::StartInput()
{
	if (!GetLiveClient())
	{
		UE_LOG(LogCameraMocap, Error, TEXT("Enable the Live Link plugin before starting camera mocap."));
		return;
	}
	if (Input.StartsWith(TEXT("subject:")))
	{
		Subject = FName(*Input.Mid(8));
		bInputReady = !Subject.IsNone();
		if (Subject.IsNone())
		{
			UE_LOG(LogCameraMocap, Error, TEXT("Specify a Live Link subject name after subject:"));
		}
		else
		{
			UE_LOG(LogCameraMocap, Display, TEXT("Consuming existing Live Link subject %s."), *Subject.ToString());
		}
		return;
	}
	if (Subject.IsNone()) { UE_LOG(LogCameraMocap, Error, TEXT("Specify a Live Link subject name.")); return; }
	if (GetLiveClient()->IsSubjectEnabled(Subject))
	{
		UE_LOG(LogCameraMocap, Error, TEXT("Live Link already has an enabled %s subject. Use subject:%s to consume it or choose a different source subject name."), *Subject.ToString(), *Subject.ToString());
		return;
	}
	if (Input.Equals(TEXT("udp"), ESearchCase::IgnoreCase))
	{
		if (OpenReceiver()) PublishSkeleton();
		return;
	}
	int32 CameraIndex = 0;
	FString Video;
	if (Input.StartsWith(TEXT("video:")) && Input.Len() > 6) Video = Input.Mid(6);
	else if (!Input.StartsWith(TEXT("camera:")) || !LexTryParseString(CameraIndex, *Input.Mid(7)) || CameraIndex < 0)
	{
		UE_LOG(LogCameraMocap, Error, TEXT("Invalid input '%s'. Use camera:0, video:<path>, udp, or subject:<name>."), *Input);
		return;
	}
	FString Error;
	NativeCapture = FCameraBodyCapture::Start(Video, CameraIndex, true, Error);
	if (!NativeCapture)
	{
		UE_LOG(LogCameraMocap, Error, TEXT("Could not start %s: %s"), *Input, *Error);
		return;
	}
	PublishSkeleton();
}

void ACameraMocapPreview::FaceDirection(FVector WorldDirection)
{
	SetActorRotation(FRotator(0.f, WorldDirection.Rotation().Yaw - BodyForward.Rotation().Yaw, 0.f));
}

bool ACameraMocapPreview::OpenReceiver()
{
	ISocketSubsystem* Network = ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM);
	if (!Network) return false;
	Socket = Network->CreateSocket(NAME_DGram, TEXT("CameraMocap"), FNetworkProtocolTypes::IPv4);
	const TSharedRef<FInternetAddr> Address = Network->CreateInternetAddr(FNetworkProtocolTypes::IPv4);
	Address->SetLoopbackAddress();
	Address->SetPort(Port);
	if (!Socket || !Socket->SetNonBlocking(true) || !Socket->Bind(*Address))
	{
		UE_LOG(LogCameraMocap, Error, TEXT("Cannot bind 127.0.0.1:%d. Stop other receiver instances and restart the preview."), Port);
		if (Socket) Network->DestroySocket(Socket);
		Socket = nullptr;
		return false;
	}
	SenderAddress = Network->CreateInternetAddr(FNetworkProtocolTypes::IPv4);
	ReceiveBuffer.SetNumUninitialized(65536);
	UE_LOG(LogCameraMocap, Display, TEXT("Listening on 127.0.0.1:%d; body=%s bones=%d"),
		Port, *BodyMesh->GetName(), BindComponent.Num());
	return true;
}

void ACameraMocapPreview::PublishSkeleton()
{
	ILiveLinkClient* Client = GetLiveClient();
	if (!Client) return;
	LiveSource = MakeShared<FCameraMocapLiveSource>();
	const FGuid Guid = Client->AddSource(LiveSource);
	LiveSource->Guid = Guid;
	const auto& Rig = BodyMesh->GetRefSkeleton();
	FLiveLinkStaticDataStruct Data(FLiveLinkSkeletonStaticData::StaticStruct());
	auto* Skeleton = Data.Cast<FLiveLinkSkeletonStaticData>();
	for (int32 I = 0; I < Rig.GetNum(); ++I)
	{
		Skeleton->BoneNames.Add(Rig.GetBoneName(I));
		Skeleton->BoneParents.Add(Rig.GetParentIndex(I));
	}
	Skeleton->PropertyNames = LandmarkProperties();
	Client->PushSubjectStaticData_AnyThread({Guid, Subject}, ULiveLinkAnimationRole::StaticClass(), MoveTemp(Data));
	bInputReady = true;
	UE_LOG(LogCameraMocap, Display, TEXT("Published %s Live Link skeleton from %s."), *Subject.ToString(), *Input);
}

void ACameraMocapPreview::CloseInput()
{
	NativeCapture.Reset();
	if (Socket)
	{
		Socket->Close();
		ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM)->DestroySocket(Socket);
		Socket = nullptr;
	}
}

void ACameraMocapPreview::EndPlay(const EEndPlayReason::Type Reason)
{
	if (StudioCharacter.IsValid())
	{
		StudioCharacter->SetActorHiddenInGame(false);
		StudioCharacter->SetActorEnableCollision(bStudioCharacterCollision);
		if (!Body->IsVisible()) StudioCharacter->RestoreStudioPose();
	}
	CloseInput();
	if (LiveSource)
	{
		if (auto* Client = GetLiveClient()) Client->RemoveSource(LiveSource);
		LiveSource.Reset();
	}
	Super::EndPlay(Reason);
}

void ACameraMocapPreview::UpdateBodyPoint(int32 Index, const FVector& Position, float Visibility)
{
	CameraPoints[Index] = Position;
	Points[Index] = 100.0 * (Position.X * CameraRight - Position.Y * BodyUp - Position.Z * BodyForward);
	Confidence[Index] = Visibility;
}

bool ACameraMocapPreview::AcceptPacket(const uint8* Bytes, int32 Size, int32 SenderPort, double Now)
{
	if (Size < HeaderBytes || FMemory::Memcmp(Bytes, "MCP1", 4) != 0 || Bytes[4] != 1 || Bytes[5] > 1) return false;
	const bool bHasPose = Bytes[5] == 1;
	const uint16 Count = ReadValue<uint16>(Bytes + 6);
	if (Count != (bHasPose ? 33 : 0) || Size != (bHasPose ? PoseBytes : HeaderBytes)) return false;
	const uint32 NewSequence = ReadValue<uint32>(Bytes + 8);
	const uint64 NewMicros = ReadValue<uint64>(Bytes + 12);
	if (bHaveFrame && Now - LastArrival < StaleSeconds)
	{
		if (SenderPort == LastSenderPort)
		{
			const bool bFreshRestart = NewSequence <= 1 && NewMicros > CaptureMicros && NewSequence < Sequence;
			if (!bFreshRestart && int32(NewSequence - Sequence) <= 0) return false;
		}
		else if (NewMicros <= CaptureMicros) return false;
	}
	// Validate the whole frame before replacing the previously accepted pose.
	for (int32 I = 0; I < Count; ++I)
	{
		const uint8* P = Bytes + HeaderBytes + 16 * I;
		for (int32 Axis = 0; Axis < 3; ++Axis)
		{
			const float V = ReadValue<float>(P + 4 * Axis);
			if (!FMath::IsFinite(V) || FMath::Abs(V) > 10.f) return false;
		}
		const float Vis = ReadValue<float>(P + 12);
		if (!FMath::IsFinite(Vis) || Vis < 0.f || Vis > 1.f) return false;
	}
	for (int32 I = 0; I < Count; ++I)
	{
		const uint8* P = Bytes + HeaderBytes + 16 * I;
		UpdateBodyPoint(I, FVector(ReadValue<float>(P), ReadValue<float>(P + 4), ReadValue<float>(P + 8)), ReadValue<float>(P + 12));
	}
	// A new sender socket identifies a restarted process even if its first frame
	// arrives in the same game tick as the old stream's last frame.
	if (bHaveFrame && LastSenderPort != SenderPort) SetTracking(false);
	bHaveFrame = true;
	LastArrival = Now;
	Sequence = NewSequence;
	CaptureMicros = NewMicros;
	LastSenderPort = SenderPort;
	++Accepted;
	SetTracking(bHasPose);
	return true;
}

void ACameraMocapPreview::SetTracking(bool bNewTracking)
{
	if (bTracking == bNewTracking) return;
	bTracking = bNewTracking;
	if (!bTracking)
	{
		FloorContact = FCameraFloorContact();
		AirborneClearanceCm = 0.;
	}
	++TrackingGeneration;
	UE_LOG(LogCameraMocap, Display, TEXT("Body tracking %s (sequence=%u)"), bTracking ? TEXT("acquired") : TEXT("lost"), Sequence);
}

void ACameraMocapPreview::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (!bInputReady) return;
	if (LiveSource && (!LiveSource->bAttached.Load() || !GetLiveClient()))
	{
		// Removing the source in the Live Link panel must release its camera.
		CloseInput();
		LiveSource.Reset();
		bHaveFrame = false;
		SetTracking(false);
	}
	const double Now = FPlatformTime::Seconds();
	if (bTracking && Now - LastArrival > StaleSeconds) SetTracking(false);
	bool bReceived = false;
	if (NativeCapture)
	{
		FCameraBodyFrame Frame;
		if (NativeCapture->Poll(Frame))
		{
			const bool bGood = Frame.bTracked && Frame.Points.Num() == 33 && Frame.Visibility.Num() == 33;
			if (bGood)
				for (int32 I = 0; I < 33; ++I) UpdateBodyPoint(I, Frame.Points[I], Frame.Visibility[I]);
			Sequence = Frame.Sequence;
			CaptureMicros = Frame.CaptureMicros;
			bHaveFrame = true;
			LastArrival = Now;
			++Accepted;
			SetTracking(bGood);
			LastPlaybackPass = Frame.PlaybackPass;
			AirborneClearanceCm = FloorContact.Update(Frame);
			bReceived = true;
		}
	}
	// Nonblocking receive also drains zero-length datagrams. Polling pending byte
	// counts could leave such a datagram at the front of the socket queue.
	for (int32 I = 0; Socket && I < 128; ++I)
	{
		int32 Size = 0;
		if (!Socket->RecvFrom(ReceiveBuffer.GetData(), ReceiveBuffer.Num(), Size, *SenderAddress)) break;
		if (AcceptPacket(ReceiveBuffer.GetData(), Size, SenderAddress->GetPort(), Now)) bReceived = true;
		else ++Rejected;
	}
	if (bHaveFrame && LiveSource)
	{
		LiveSource->bTracked.Store(bTracking);
		PublishPose(DeltaSeconds);
	}
	if (!ApplyLiveLinkPose(Now)) ClearLiveLinkPose();
	if (bReceived && bTracking) ++PosedFrames;
	if ((bHaveFrame || bLivePose) && Now >= NextStatsTime)
	{
		ReportStatus();
		NextStatsTime = Now + 2.0;
	}
}

void ACameraMocapPreview::ReportStatus() const
{
	UE_LOG(LogCameraMocap, Display,
		TEXT("MCP1 listening=%d tracked=%d accepted=%llu rejected=%llu posed=%llu sequence=%u capture_us=%llu max_local_delta_deg=%.2f pelvis_drop_cm=%.2f peak_pelvis_drop_cm=%.2f live_subject=%s live_applied=%llu max_visible_delta_deg=%.2f live_peak_pelvis_drop_cm=%.2f clearance_cm=%.2f"),
		Socket != nullptr, bTracking, Accepted, Rejected, PosedFrames, Sequence, CaptureMicros, MaxRotationDegrees, PelvisDropCm, PeakPelvisDropCm,
		*Subject.ToString(), LiveApplied, MaxVisibleDeltaDegrees, LivePeakPelvisDropCm, AirborneClearanceCm);
}

ACameraMocapPreview* ACameraMocapPreview::FindInWorld(UWorld* World)
{
	return FindPreview(World);
}

bool ACameraMocapPreview::GetCameraFrame(TArray<FVector>& OutPointsMeters, TArray<float>& OutVisibility,
	uint32& OutSequence, uint64& OutCaptureMicros) const
{
	if (!bLiveTracked || FPlatformTime::Seconds() - LastLiveArrival > StaleSeconds) return false;
	OutPointsMeters = LiveCameraPoints;
	OutVisibility = LiveVisibility;
	OutSequence = LiveSequence;
	OutCaptureMicros = LiveCaptureMicros;
	return true;
}

void ACameraMocapPreview::PublishPose(float DeltaSeconds)
{
	const FReferenceSkeleton& Rig = BodyMesh->GetRefSkeleton();
	const auto& BindLocal = Rig.GetRefBonePose();
	auto& Pose = SolvedLocal;
	if (Pose.Num() != BindLocal.Num()) return;

	// Retain reference bone lengths. Each observed segment points its corresponding
	// mesh bone toward the next joint, compensating for the solved parent transform.
	struct FAim { FVector RestLocalDirection; FVector TargetDirection; };
	TMap<int32, FAim> Aims;
	TMap<int32, FQuat> Orientations;
	const auto AddSegment = [&](const FName Bone, const FName Child, int32 From, int32 To)
	{
		if (!bTracking || Confidence[From] < MinVisibility || Confidence[To] < MinVisibility) return;
		const FVector Target = (Points[To] - Points[From]).GetSafeNormal();
		const int32 B = Rig.FindBoneIndex(Bone);
		const int32 C = Rig.FindBoneIndex(Child);
		if (B == INDEX_NONE || C == INDEX_NONE || Target.IsNearlyZero()) return;
		const FVector Rest = BindComponent[B].InverseTransformVectorNoScale(
			BindComponent[C].GetLocation() - BindComponent[B].GetLocation()).GetSafeNormal();
		if (!Rest.IsNearlyZero()) Aims.Add(B, FAim{Rest, Target});
	};
	const FQuat ReferenceAxes = FRotationMatrix::MakeFromYZ(-CameraRight, BodyUp).ToQuat();
	const auto AddOrientation = [&](const FName Bone, const FVector& Lateral, const FVector& Up)
	{
		const int32 B = Rig.FindBoneIndex(Bone);
		if (B == INDEX_NONE || FVector::CrossProduct(Lateral, Up).IsNearlyZero()) return;
		const FQuat TargetAxes = FRotationMatrix::MakeFromYZ(-Lateral, Up).ToQuat();
		Orientations.Add(B, TargetAxes * ReferenceAxes.Inverse() * BindComponent[B].GetRotation());
	};

	if (bTracking)
	{
		if (FMath::Min(FMath::Min(Confidence[11], Confidence[12]), FMath::Min(Confidence[23], Confidence[24])) >= MinVisibility)
		{
			const FVector Up = (Points[11] + Points[12] - Points[23] - Points[24]).GetSafeNormal();
			AddOrientation(TEXT("pelvis"), Points[23] - Points[24], Up);
			AddOrientation(TEXT("spine_03"), Points[11] - Points[12], Up);
		}
		if (FMath::Min3(Confidence[0], Confidence[7], Confidence[8]) >= MinVisibility)
		{
			const FVector Left = Points[7] - Points[8];
			const FVector Face = Points[0] - (Points[7] + Points[8]) * 0.5;
			AddOrientation(TEXT("head"), Left, FVector::CrossProduct(Face, -Left));
		}
		AddSegment(TEXT("upperarm_l"), TEXT("lowerarm_l"), 11, 13);
		AddSegment(TEXT("lowerarm_l"), TEXT("hand_l"), 13, 15);
		AddSegment(TEXT("hand_l"), TEXT("index_01_l"), 15, 19);
		AddSegment(TEXT("upperarm_r"), TEXT("lowerarm_r"), 12, 14);
		AddSegment(TEXT("lowerarm_r"), TEXT("hand_r"), 14, 16);
		AddSegment(TEXT("hand_r"), TEXT("index_01_r"), 16, 20);
		AddSegment(TEXT("thigh_l"), TEXT("calf_l"), 23, 25);
		AddSegment(TEXT("calf_l"), TEXT("foot_l"), 25, 27);
		AddSegment(TEXT("foot_l"), TEXT("ball_l"), 27, 31);
		AddSegment(TEXT("thigh_r"), TEXT("calf_r"), 24, 26);
		AddSegment(TEXT("calf_r"), TEXT("foot_r"), 26, 28);
		AddSegment(TEXT("foot_r"), TEXT("ball_r"), 28, 32);
	}
	const double Alpha = 1.0 - FMath::Exp(-(bTracking ? 24.0 : 10.0) * DeltaSeconds);
	MaxRotationDegrees = 0.f;
	// Solve FK from the reference hip height each tick. The final vertical offset
	// is absolute so packet loss and repeated frames cannot accumulate drift.
	Pose[Pelvis].SetTranslation(BindLocal[Pelvis].GetTranslation());
	for (int32 B = 0; B < Pose.Num(); ++B)
	{
		const int32 Parent = Rig.GetParentIndex(B);
		const FQuat ParentRot = Parent == INDEX_NONE ? FQuat::Identity : SolvedComponent[Parent].GetRotation();
		FQuat TargetLocal = BindLocal[B].GetRotation();
		if (const auto* Target = Orientations.Find(B))
		{
			TargetLocal = ParentRot.Inverse() * *Target;
		}
		else if (const FAim* Aim = Aims.Find(B))
		{
			const FQuat Base = ParentRot * TargetLocal;
			const FQuat Swing = FQuat::FindBetweenNormals(Base.RotateVector(Aim->RestLocalDirection), Aim->TargetDirection);
			TargetLocal = ParentRot.Inverse() * Swing * Base;
		}
		Pose[B].SetRotation(FQuat::Slerp(Pose[B].GetRotation(), TargetLocal.GetNormalized(), Alpha).GetNormalized());
		SolvedComponent[B] = Parent == INDEX_NONE ? Pose[B] : Pose[B] * SolvedComponent[Parent];
		MaxRotationDegrees = FMath::Max(MaxRotationDegrees, float(FMath::RadiansToDegrees(
			BindLocal[B].GetRotation().AngularDistance(Pose[B].GetRotation()))));
	}
	PelvisDropCm = GroundPose(Pose, AirborneClearanceCm, [this](int32 I) { return bTracking && Confidence[I] >= MinVisibility; });
	PeakPelvisDropCm = FMath::Max(PeakPelvisDropCm, PelvisDropCm);
	FLiveLinkFrameDataStruct Frame(FLiveLinkAnimationFrameData::StaticStruct());
	FLiveLinkAnimationFrameData& Animation = *Frame.Cast<FLiveLinkAnimationFrameData>();
	Animation.Transforms = Pose;
	auto& Meta = Animation.MetaData.StringMetaData;
	Meta.Add(TrackedKey, bTracking ? TEXT("1") : TEXT("0"));
	Meta.Add(SequenceKey, LexToString(Sequence));
	Meta.Add(CaptureKey, LexToString(CaptureMicros));
	Meta.Add(ClearanceKey, LexToString(AirborneClearanceCm));
	Meta.Add(GenerationKey, LexToString(TrackingGeneration));
	Animation.PropertyValues.Reserve(33 * 4);
	for (int32 I = 0; I < 33; ++I)
	{
		Animation.PropertyValues.Add(static_cast<float>(CameraPoints[I].X));
		Animation.PropertyValues.Add(static_cast<float>(CameraPoints[I].Y));
		Animation.PropertyValues.Add(static_cast<float>(CameraPoints[I].Z));
		Animation.PropertyValues.Add(Confidence[I]);
	}
	if (auto* Client = GetLiveClient(); Client && LiveSource->bAttached.Load())
		Client->PushSubjectFrameData_AnyThread({LiveSource->Guid, Subject}, MoveTemp(Frame));
}

double ACameraMocapPreview::GroundPose(TArray<FTransform>& LocalPose, double ClearanceCm, TFunctionRef<bool(int32)> IsVisible) const
{
	const FReferenceSkeleton& Rig = BodyMesh->GetRefSkeleton();
	const FVector Up = Body->GetComponentTransform().InverseTransformVectorNoScale(FVector::UpVector);
	double Lowest = DBL_MAX;
	for (const FSupportPoint& Point : SupportPoints)
	{
		if (Point.Landmark != INDEX_NONE && !IsVisible(Point.Landmark)) continue;
		const FTransform Bone = FAnimationRuntime::GetComponentSpaceTransform(Rig, LocalPose, Point.Bone);
		const double Height = FVector::DotProduct(Up, Bone.TransformPosition(Point.LocalOffset)) - Point.Radius;
		Lowest = FMath::Min(Lowest, Height);
	}
	if (Lowest == DBL_MAX) return 0.;
	const FVector Correction = (ClearanceCm - Lowest) * Up;
	const int32 Parent = Rig.GetParentIndex(Pelvis);
	LocalPose[Pelvis].AddToTranslation(Parent == INDEX_NONE ? Correction :
		FAnimationRuntime::GetComponentSpaceTransform(Rig, LocalPose, Parent).InverseTransformVector(Correction));
	return Lowest - ClearanceCm;
}

bool ACameraMocapPreview::ApplyLiveLinkPose(double Now)
{
	ILiveLinkClient* Client = GetLiveClient();
	FLiveLinkSubjectFrameData Sample;
	if (!Client || !Client->EvaluateFrame_AnyThread(Subject, ULiveLinkAnimationRole::StaticClass(), Sample))
		return false;
	const auto* Static = Sample.StaticData.Cast<FLiveLinkSkeletonStaticData>();
	const auto* Frame = Sample.FrameData.Cast<FLiveLinkAnimationFrameData>();
	if (!Static || !Frame || Static->BoneNames.Num() != Frame->Transforms.Num() ||
		Static->BoneParents.Num() != Static->BoneNames.Num()) return false;

	const auto& Rig = BodyMesh->GetRefSkeleton();
	if (SourceBoneNames != Static->BoneNames || SourceBoneParents != Static->BoneParents)
	{
		SourceBoneNames = Static->BoneNames;
		SourceBoneParents = Static->BoneParents;
		TargetBoneIndices.Init(INDEX_NONE, SourceBoneNames.Num());
		for (int32 I = 0; I < SourceBoneNames.Num(); ++I)
		{
			const int32 Target = Rig.FindBoneIndex(SourceBoneNames[I]);
			if (Target == INDEX_NONE) continue;
			const int32 Parent = Rig.GetParentIndex(Target);
			const int32 SourceParent = SourceBoneParents[I];
			// A local transform is valid only in its own parent's coordinate space.
			if ((Parent == INDEX_NONE && SourceParent == INDEX_NONE) ||
				(Parent != INDEX_NONE && SourceBoneNames.IsValidIndex(SourceParent) && Rig.GetBoneName(Parent) == SourceBoneNames[SourceParent]))
				TargetBoneIndices[I] = Target;
		}
		if (!TargetBoneIndices.Contains(Pelvis))
		{
			TargetBoneIndices.Reset();
			UE_LOG(LogCameraMocap, Warning, TEXT("Live Link subject %s needs a compatible pelvis hierarchy for this body."), *Subject.ToString());
		}
	}
	if (TargetBoneIndices.IsEmpty()) return false;
	for (const FTransform& Transform : Frame->Transforms)
		if (Transform.ContainsNaN() || !Transform.GetRotation().IsNormalized()) return false;

	const auto& Meta = Frame->MetaData.StringMetaData;
	const FString* Tracked = Meta.Find(TrackedKey);
	uint32 SampleSequence = 0, ProducerGeneration = 0;
	uint64 SampleMicros = 0;
	if (Tracked)
	{
		const FString* Id = Meta.Find(SequenceKey);
		const FString* Time = Meta.Find(CaptureKey);
		const FString* Generation = Meta.Find(GenerationKey);
		if (!Id || !Time || !Generation || !LexTryParseString(SampleSequence, **Id) ||
			!LexTryParseString(SampleMicros, **Time) || !LexTryParseString(ProducerGeneration, **Generation)) return false;
	}
	const bool bTrackedSample = !Tracked || *Tracked == TEXT("1");
	const double SampleId = Tracked ? static_cast<double>(SampleMicros) : Frame->WorldTime.GetSourceTime();
	const bool bNewSample = LastLiveSample != SampleId || SampleSequence != LiveSequence || ProducerGeneration != LiveProducerGeneration;
	if (bNewSample) LastLiveArrival = Now;
	if (bTrackedSample && Now - LastLiveArrival > StaleSeconds) return false;

	const FString* FloorClearance = Meta.Find(ClearanceKey);
	double Clearance = 0.;
	if (FloorClearance && (!LexTryParseString(Clearance, **FloorClearance) || !FMath::IsFinite(Clearance) || Clearance < 0.))
		return false;
	auto& Visible = Body->BoneSpaceTransforms;
	const auto& Bind = Rig.GetRefBonePose();
	Visible = Bind;
	MaxVisibleDeltaDegrees = 0.f;
	for (int32 I = 0; I < TargetBoneIndices.Num(); ++I)
	{
		const int32 Target = TargetBoneIndices[I];
		if (Target == INDEX_NONE) continue;
		Visible[Target] = Frame->Transforms[I];
		MaxVisibleDeltaDegrees = FMath::Max(MaxVisibleDeltaDegrees, float(FMath::RadiansToDegrees(
			Bind[Target].GetRotation().AngularDistance(Visible[Target].GetRotation()))));
	}
	// Local bone rotations can move a planted sole through the floor during Live Link interpolation.
	// Enforce contact again on the evaluated pose using the receiving mesh's proportions.
	if (FloorClearance)
	{
		GroundPose(Visible, Clearance, [&](int32 I) {
			return bTrackedSample && Frame->PropertyValues.Num() == 33 * 4 && Frame->PropertyValues[4 * I + 3] >= MinVisibility;
		});
	}
	Body->MarkRefreshTransformDirty();
	Body->RefreshBoneTransforms();
	const FVector PelvisLocation = Body->GetBoneTransform(Pelvis, FTransform::Identity).GetTranslation();
	LivePeakPelvisDropCm = FMath::Max(LivePeakPelvisDropCm, FVector::DotProduct(BindComponent[Pelvis].GetTranslation() - PelvisLocation, BodyUp));

	const bool bHasLandmarks = bTrackedSample && Tracked && Static->PropertyNames == LandmarkProperties() &&
		Frame->PropertyValues.Num() == 33 * 4;
	if (bLiveTracked != bHasLandmarks || ProducerGeneration != LiveProducerGeneration) ++LiveTrackingGeneration;
	bLiveTracked = bHasLandmarks;
	if (bHasLandmarks)
	{
		LiveCameraPoints.SetNumUninitialized(33);
		LiveVisibility.SetNumUninitialized(33);
		for (int32 I = 0; I < 33; ++I)
		{
			const float* L = &Frame->PropertyValues[4 * I];
			LiveCameraPoints[I] = FVector(L[0], L[1], L[2]);
			LiveVisibility[I] = L[3];
			if (LiveCameraPoints[I].ContainsNaN() || !FMath::IsFinite(L[3]) || L[3] < 0 || L[3] > 1)
				bLiveTracked = false;
		}
	}
	bLivePose = true;
	LastLiveSample = SampleId;
	LiveSequence = SampleSequence;
	LiveCaptureMicros = SampleMicros;
	LiveProducerGeneration = ProducerGeneration;
	if (bNewSample && bTrackedSample) ++LiveApplied;
	return true;
}

void ACameraMocapPreview::ClearLiveLinkPose()
{
	if (!bLivePose) return;
	bLivePose = false;
	if (bLiveTracked) ++LiveTrackingGeneration;
	bLiveTracked = false;
	MaxVisibleDeltaDegrees = 0.f;
	Body->BoneSpaceTransforms = BodyMesh->GetRefSkeleton().GetRefBonePose();
	Body->MarkRefreshTransformDirty();
	Body->RefreshBoneTransforms();
}
