#if WITH_DEV_AUTOMATION_TESTS

#include "CameraMocap/CameraMocapPreview.h"
#include "Components/PoseableMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/World.h"
#include "Features/IModularFeatures.h"
#include "ILiveLinkClient.h"
#include "Misc/AutomationTest.h"
#include "Misc/CommandLine.h"
#include "Roles/LiveLinkAnimationRole.h"
#include "Roles/LiveLinkAnimationTypes.h"

namespace
{
	class FVerifyCameraBodySubject final : public IAutomationLatentCommand
	{
	public:
		explicit FVerifyCameraBodySubject(FAutomationTestBase& InTest) : Test(InTest) {}

		bool Update() override
		{
			const double Now = FPlatformTime::Seconds();
			if (Now > Deadline)
			{
				Test.AddError(FString::Printf(TEXT("Timed out during Live Link test phase %d; last applied frame count %llu."),
					Phase, Receiver.IsValid() ? uint64(Receiver->GetAppliedLiveLinkFrames()) : 0ull));
				return Finish();
			}
			if (Phase == 0)
			{
				UWorld* World = nullptr;
				for (const FWorldContext& Context : GEngine->GetWorldContexts())
				{
					if (Context.WorldType == EWorldType::Game || Context.WorldType == EWorldType::PIE)
					{
						World = Context.World();
						if (World && ACameraMocapPreview::FindInWorld(World)) break;
						World = nullptr;
					}
				}
				if (!World) return false;
				auto& Features = IModularFeatures::Get();
				if (!Features.IsModularFeatureAvailable(ILiveLinkClient::ModularFeatureName)) return false;
				Client = &Features.GetModularFeature<ILiveLinkClient>(ILiveLinkClient::ModularFeatureName);
				for (const FLiveLinkSubjectKey& Key : Client->GetSubjects(false, false))
				{
					if (Key.SubjectName.Name != Subject) continue;
					FLiveLinkSubjectFrameData Data;
					if (!Client->EvaluateFrame_AnyThread(Key.SubjectName, ULiveLinkAnimationRole::StaticClass(), Data)) continue;
					const auto* Skeleton = Data.StaticData.Cast<FLiveLinkSkeletonStaticData>();
					const auto* Animation = Data.FrameData.Cast<FLiveLinkAnimationFrameData>();
					if (!Skeleton || !Animation || !Skeleton->BoneNames.Contains(FName(TEXT("thigh_l"))) ||
						Skeleton->BoneNames.Num() != Animation->Transforms.Num()) continue;
					SourceKey = Key;
					ACameraMocapPreview* Producer = ACameraMocapPreview::FindInWorld(World);
					const auto* ProducerMesh = Producer->FindComponentByClass<UPoseableMeshComponent>();
					USkeletalMesh* Mesh = ProducerMesh ? Cast<USkeletalMesh>(ProducerMesh->GetSkinnedAsset()) : nullptr;
					if (!Mesh) return false;
					const FTransform Transform(FVector(0.0, 300.0, 0.0));
					Receiver = World->SpawnActorDeferred<ACameraMocapPreview>(ACameraMocapPreview::StaticClass(), Transform);
					if (!Receiver.IsValid()) { Test.AddError(TEXT("Failed to create independent Live Link consumer")); return true; }
					Receiver->SetBodyMesh(Mesh);
					Receiver->SetInput(TEXT("subject:CameraBody"), Subject);
					Receiver->FinishSpawning(Transform);
					Body = Receiver->FindComponentByClass<UPoseableMeshComponent>();
					if (!Body.IsValid() || Body->GetSkinnedAsset() != Mesh) { Test.AddError(TEXT("Missing consumer body mesh")); return Finish(); }
					Thigh = Body->GetBoneIndex(FName(TEXT("thigh_l")));
					if (Thigh == INDEX_NONE) { Test.AddError(TEXT("Missing consumer thigh")); return Finish(); }
					++Phase;
					break;
				}
				return false;
			}
			if (!Receiver.IsValid() || !Body.IsValid()) { Test.AddError(TEXT("Consumer disappeared")); return Finish(); }

			const uint64 Applied = Receiver->GetAppliedLiveLinkFrames();
			if (Phase == 1)
			{
				if (Applied == 0 || !Body->BoneSpaceTransforms.IsValidIndex(Thigh)) return false;
				const FQuat Current = Body->BoneSpaceTransforms[Thigh].GetRotation();
				if (FirstApplied == 0) { FirstApplied = Applied; FirstRotation = Current; }
				const double Angle = FMath::RadiansToDegrees(Current.AngularDistance(FirstRotation));
				if (Applied - FirstApplied < 8 || Angle < 2.0) return false;
				TArray<FVector> Points;
				TArray<float> Visibility;
				uint32 Sequence;
				uint64 CaptureTime;
				if (!Receiver->GetCameraFrame(Points, Visibility, Sequence, CaptureTime)) return false;
				Test.TestEqual(TEXT("33 gesture landmarks reached the subject-only consumer"), Points.Num(), 33);
				Test.TestEqual(TEXT("33 visibility values reached the subject-only consumer"), Visibility.Num(), 33);
				Test.AddInfo(FString::Printf(TEXT("Independent CameraBody consumer on %s applied %llu samples; visible thigh changed %.2f degrees."),
					*Body->GetSkinnedAsset()->GetName(), Applied, Angle));
				Client->SetSubjectEnabled(SourceKey, false);
				ReenableOnExit = true;
				WaitUntil = Now + 0.7;
				++Phase;
				return false;
			}
			if (Now < WaitUntil) return false;
			if (Phase == 2)
			{
				Test.TestFalse(TEXT("Subject disabled in Live Link"), Client->IsSubjectEnabled(SourceKey, true));
				PausedApplied = Applied;
				TArray<FVector> Points;
				TArray<float> Visibility;
				uint32 Sequence;
				uint64 CaptureTime;
				Test.TestFalse(TEXT("Disabled subject stops gesture input"), Receiver->GetCameraFrame(Points, Visibility, Sequence, CaptureTime));
				WaitUntil = Now + 0.5;
				++Phase;
				return false;
			}
			if (Phase == 3)
			{
				Test.TestEqual(TEXT("No body frames bypass a disabled Live Link subject"), Applied, PausedApplied);
				Client->SetSubjectEnabled(SourceKey, true);
				ReenableOnExit = false;
				++Phase;
				return false;
			}
			if (Applied <= PausedApplied + 2) return false;
			Test.AddInfo(TEXT("Disabling CameraBody stopped updates; re-enabling it resumed live movement."));
			return Finish();
		}

	private:
		bool Finish()
		{
			if (ReenableOnExit && Client) Client->SetSubjectEnabled(SourceKey, true);
			if (Receiver.IsValid()) Receiver->Destroy();
			return true;
		}
		FAutomationTestBase& Test;
		ILiveLinkClient* Client = nullptr;
		FLiveLinkSubjectKey SourceKey;
		const FName Subject{TEXT("CameraBody")};
		TWeakObjectPtr<ACameraMocapPreview> Receiver;
		TWeakObjectPtr<UPoseableMeshComponent> Body;
		const double Deadline = FPlatformTime::Seconds() + 45.0;
		double WaitUntil = 0.0;
		int32 Phase = 0;
		int32 Thigh = INDEX_NONE;
		FQuat FirstRotation = FQuat::Identity;
		uint64 FirstApplied = 0;
		uint64 PausedApplied = 0;
		bool ReenableOnExit = false;
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCameraBodyLiveLinkTest, "MoCapSandbox.Camera.LiveLinkBody",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FCameraBodyLiveLinkTest::RunTest(const FString& Parameters)
{
	FString Input;
	if (!FParse::Value(FCommandLine::Get(), TEXT("MocapInput="), Input) || !Input.StartsWith(TEXT("video:")))
	{
		AddInfo(TEXT("Run Tools/Test-Mocap.ps1 -Check LiveLink to exercise the native video source."));
		return true;
	}
	ADD_LATENT_AUTOMATION_COMMAND(FVerifyCameraBodySubject(*this));
	return true;
}

#endif
