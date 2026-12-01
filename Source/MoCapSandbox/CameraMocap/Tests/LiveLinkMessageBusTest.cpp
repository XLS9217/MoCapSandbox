#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR

#include "CameraMocap/CameraMocapPreview.h"
#include "Components/PoseableMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "Features/IModularFeatures.h"
#include "HAL/FileManager.h"
#include "ILiveLinkClient.h"
#include "LiveLinkMessageBusSourceFactory.h"
#include "LiveLinkSubjectSettings.h"
#include "Misc/AutomationTest.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Roles/LiveLinkAnimationRole.h"
#include "Roles/LiveLinkAnimationTypes.h"

namespace MocapLiveLinkBusTest
{
	const FName Subject(TEXT("CameraBody"));

	ACameraMocapPreview* Preview()
	{
		for (const FWorldContext& Context : GEngine->GetWorldContexts())
		{
			if ((Context.WorldType == EWorldType::Game || Context.WorldType == EWorldType::PIE) && Context.World())
			{
				if (auto* Actor = ACameraMocapPreview::FindInWorld(Context.World()))
				{
					return Actor;
				}
			}
		}
		return nullptr;
	}

	ILiveLinkClient* Client()
	{
		auto& Features = IModularFeatures::Get();
		return Features.IsModularFeatureAvailable(ILiveLinkClient::ModularFeatureName) ?
			&Features.GetModularFeature<ILiveLinkClient>(ILiveLinkClient::ModularFeatureName) : nullptr;
	}

	bool WriteMarker(const FString& Path, const FString& Contents)
	{
		// Readers poll from another process. Publish the complete result atomically.
		const FString Temp = Path + TEXT(".tmp");
		return FFileHelper::SaveStringToFile(Contents, *Temp) && IFileManager::Get().Move(*Path, *Temp, false);
	}

	class FSender final : public IAutomationLatentCommand
	{
	public:
		FSender(FAutomationTestBase& InTest, const FString& InDir) : Test(InTest), Dir(InDir) {}

		bool Update() override
		{
			const double Now = FPlatformTime::Seconds();
			if (Now >= Deadline)
			{
				Test.AddError(bReady ? TEXT("Timed out waiting for the Message Bus receiver.") :
					TEXT("Timed out enabling rebroadcast on the active native CameraBody subject."));
				return true;
			}
			if (bReady)
			{
				FString Result;
				if (!FFileHelper::LoadFileToString(Result, *(Dir / TEXT("receiver.done")))) return false;
				Test.TestEqual(TEXT("Remote receiver acquired traced animation and visible motion"), Result, FString(TEXT("ok")));
				return true;
			}
			ILiveLinkClient* Live = Client();
			const auto* Actor = Preview();
			if (!Live || !Actor || Actor->GetAppliedLiveLinkFrames() < 2) return false;
			for (const FLiveLinkSubjectKey& Key : Live->GetSubjects(false, false))
			{
				if (Key.SubjectName.Name != Subject || !Live->IsSubjectEnabled(Key, true)) continue;
				if (auto* Settings = Cast<ULiveLinkSubjectSettings>(Live->GetSubjectSettings(Key)))
				{
					Settings->bRebroadcastSubject = true;
					bReady = WriteMarker(Dir / TEXT("sender.ready"), TEXT("LiveLink Rebroadcast"));
					if (!bReady) { Test.AddError(TEXT("Could not write the Live Link sender marker.")); return true; }
					Test.AddInfo(TEXT("Enabled stock Live Link Message Bus rebroadcast on CameraBody."));
					break;
				}
			}
			return false;
		}
	private:
		FAutomationTestBase& Test;
		FString Dir;
		const double Deadline = FPlatformTime::Seconds() + 150.0;
		bool bReady = false;
	};

	class FReceiver final : public IAutomationLatentCommand
	{
	public:
		FReceiver(FAutomationTestBase& InTest, const FString& InDir) : Test(InTest), Dir(InDir) {}

		bool Update() override
		{
			ILiveLinkClient* Live = Client();
			if (FPlatformTime::Seconds() >= Deadline)
			{
				const FString Status = Live && Source.IsValid() ? Live->GetSourceStatus(Source).ToString() : TEXT("not created");
				return Finish(FString::Printf(TEXT("Timed out receiving CameraBody over Message Bus. Source status %s, first applied frame %llu."),
					*Status, FirstApplied));
			}
			if (!Live) return false;
			if (!Source.IsValid())
			{
				// Same factory and provider name as the Live Link window's Message Bus Source menu.
				auto Peer = GetDefault<ULiveLinkMessageBusSourceFactory>()->CreateSource(TEXT("Name=\"LiveLink Rebroadcast\""));
				if (!Peer) return Finish(TEXT("Could not create the engine Message Bus source."));
				Source = Live->AddSource(Peer);
				if (!Source.IsValid()) return Finish(TEXT("Could not register the Message Bus source."));
				return false;
			}
			const FLiveLinkSubjectKey Key(Source, Subject);
			if (!Live->IsSubjectEnabled(Key, true)) return false;
			FLiveLinkSubjectFrameData Frame;
			if (!Live->EvaluateFrameFromSource_AnyThread(Key, ULiveLinkAnimationRole::StaticClass(), Frame)) return false;
			const auto* Skeleton = Frame.StaticData.Cast<FLiveLinkSkeletonStaticData>();
			const auto* Animation = Frame.FrameData.Cast<FLiveLinkAnimationFrameData>();
			if (!Skeleton || !Animation || Skeleton->BoneNames.Num() != Animation->Transforms.Num())
				return Finish(TEXT("Message Bus subject contains invalid animation data."));

			const auto* Actor = Preview();
			const auto* Body = Actor ? Actor->FindComponentByClass<UPoseableMeshComponent>() : nullptr;
			if (!Body || !Body->GetSkinnedAsset()) return false;
			const int32 Thigh = Body->GetBoneIndex(TEXT("thigh_l"));
			if (!Body->BoneSpaceTransforms.IsValidIndex(Thigh)) return Finish(TEXT("Remote preview mesh has no left thigh."));
			const uint64 Applied = Actor->GetAppliedLiveLinkFrames();
			if (!Applied) return false;
			const FQuat Current = Body->BoneSpaceTransforms[Thigh].GetRotation();
			if (!FirstApplied)
			{
				FirstApplied = Applied;
				FirstRotation = Current;
				return false;
			}
			const double Degrees = FMath::RadiansToDegrees(Current.AngularDistance(FirstRotation));
			if (Applied - FirstApplied < 8 || Degrees < 2.0) return false;
			TArray<FVector> Points;
			TArray<float> Visibility;
			uint32 Sequence;
			uint64 Timestamp;
			if (!Actor->GetCameraFrame(Points, Visibility, Sequence, Timestamp)) return false;
			if (Points.Num() != 33 || Visibility.Num() != 33 || Timestamp == 0)
				return Finish(TEXT("Remote preview received incomplete gesture landmarks or timestamps."));
			Test.AddInfo(FString::Printf(TEXT("Received CameraBody via stock Message Bus, remote source %s, %d skeleton transforms, ")
				TEXT("%llu applied updates, %.2f degrees of visible thigh motion, 33 tracked landmarks, sequence %u."),
				*Source.ToString(), Animation->Transforms.Num(), Applied, Degrees, Sequence));
			return Finish(FString());
		}
	private:
		bool Finish(const FString& Error)
		{
			if (!Error.IsEmpty()) Test.AddError(Error);
			if (!WriteMarker(Dir / TEXT("receiver.done"), Error.IsEmpty() ? TEXT("ok") : TEXT("failed")))
			{
				Test.AddError(TEXT("Could not send the completion marker to the sender test."));
			}
			if (auto* Live = Client(); Live && Source.IsValid()) Live->RemoveSource(Source);
			return true;
		}
		FAutomationTestBase& Test;
		FString Dir;
		FGuid Source;
		const double Deadline = FPlatformTime::Seconds() + 85.0;
		uint64 FirstApplied = 0;
		FQuat FirstRotation = FQuat::Identity;
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMocapLiveLinkBusSenderTest, "MoCapSandbox.Camera.LiveLinkBusSender",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)
bool FMocapLiveLinkBusSenderTest::RunTest(const FString& Parameters)
{
	FString Dir;
	if (FParse::Value(FCommandLine::Get(), TEXT("MocapBusProbeDir="), Dir))
	{
		ADD_LATENT_AUTOMATION_COMMAND(MocapLiveLinkBusTest::FSender(*this, Dir));
	}
	else AddInfo(TEXT("Use Tools/Test-Mocap.ps1 -Check LiveLinkBus to run this paired-process test."));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMocapLiveLinkBusReceiverTest, "MoCapSandbox.Camera.LiveLinkBusReceiver",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)
bool FMocapLiveLinkBusReceiverTest::RunTest(const FString& Parameters)
{
	FString Dir;
	if (FParse::Value(FCommandLine::Get(), TEXT("MocapBusProbeDir="), Dir))
	{
		ADD_LATENT_AUTOMATION_COMMAND(MocapLiveLinkBusTest::FReceiver(*this, Dir));
	}
	else AddInfo(TEXT("Use Tools/Test-Mocap.ps1 -Check LiveLinkBus to run this paired-process test."));
	return true;
}

#endif
