#if WITH_DEV_AUTOMATION_TESTS

#include "Components/PoseableMeshComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/SkinnedAsset.h"
#include "EngineUtils.h"
#include "MoCapSandboxGameMode.h"
#include "MoCapSandboxPlayerController.h"
#include "Studio/StudioCameraPawn.h"
#include "Studio/StudioMetaHuman.h"
#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "Engine/World.h"
#include "InputKeyEventArgs.h"
#include "Misc/AutomationTest.h"

namespace
{
	class FCheckStudioControls : public IAutomationLatentCommand
	{
	public:
		explicit FCheckStudioControls(FAutomationTestBase& InTest) : Test(InTest) {}

		bool Update() override
		{
			const double Now = FPlatformTime::Seconds();
			if (!Camera.IsValid() && Phase == 0)
			{
				for (const FWorldContext& Context : GEngine->GetWorldContexts())
				{
					UWorld* World = Context.World();
					if (!World || !World->IsGameWorld() || !World->GetAuthGameMode<AMoCapSandboxGameMode>()) continue;
					Controller = Cast<AMoCapSandboxPlayerController>(World->GetFirstPlayerController());
					Camera = Controller.IsValid() ? Cast<AStudioCameraPawn>(Controller->GetPawn()) : nullptr;
					if (Camera.IsValid()) break;
				}
				if (!Camera.IsValid() && Now - Started < 10.) return false;
			}
			if (!Camera.IsValid() || !Controller.IsValid())
			{
				Test.AddError(TEXT("Expected the studio GameMode with its controller possessing a studio camera pawn."));
				return true;
			}
			if (Now < NextTime || GFrameCounter < NextFrame) return false;
			const auto Send = [this](FKey Key, EInputEvent Event, float Value = 1.f)
			{
				Controller->InputKey(FInputKeyEventArgs::CreateSimulated(Key, Event, Event == IE_Released ? 0.f : Value,
					Event == IE_Axis ? 1 : -1));
			};
			const FTransform Current = Camera->GetActorTransform();
			switch (Phase)
			{
			case 0:
				CheckPerformer(true);
				Test.TestTrue(TEXT("View originates at the free camera"), Controller->GetViewTarget() == Camera.Get());
				Test.TestNull(TEXT("Studio has no game HUD"), Controller->GetHUD());
				Origin = Current;
				Send(EKeys::W, IE_Pressed);
				Send(EKeys::MouseX, IE_Axis, 24.f);
				break;
			case 1:
				Test.TestTrue(TEXT("Camera remains parked without RMB"), Current.Equals(Origin, 0.01));
				Send(EKeys::RightMouseButton, IE_Pressed);
				Send(EKeys::MouseX, IE_Axis, 36.f);
				Send(EKeys::MouseY, IE_Axis, 12.f);
				break;
			case 2:
				Test.TestTrue(TEXT("RMB+W moves forward"), FVector::DotProduct(Current.GetLocation() - Origin.GetLocation(), Origin.Rotator().Vector()) > 0.5);
				Test.TestTrue(TEXT("Mouse X turns right"), FMath::FindDeltaAngleDegrees(Origin.Rotator().Yaw, Current.Rotator().Yaw) > 0.1);
				Test.TestTrue(TEXT("Mouse Y tilts up"), Current.Rotator().Pitch > Origin.Rotator().Pitch + 0.1);
				Send(EKeys::W, IE_Released);
				Send(EKeys::E, IE_Pressed);
				Origin = Current;
				break;
			case 3:
				Test.TestTrue(TEXT("E moves vertically"), Current.GetLocation().Z > Origin.GetLocation().Z + 0.5);
				Send(EKeys::E, IE_Released);
				Send(EKeys::RightMouseButton, IE_Released);
				Origin = Current;
				break;
			case 4:
				CheckPerformer(false);
				Test.TestTrue(TEXT("Releasing RMB parks the camera"), Current.Equals(Origin, 0.01));
				Controller->ConsoleCommand(TEXT("mocap.Start metahuman subject:StudioControlsTest"), false);
				if (OriginalPerformer.IsValid())
				{
					const auto* Pose = OriginalPerformer->FindComponentByClass<UPoseableMeshComponent>();
					Test.TestTrue(TEXT("The placed MetaHuman follows the capture rig"), Pose && Pose->LeaderPoseComponent.IsValid());
				}
				Controller->ConsoleCommand(TEXT("mocap.Stop"), false);
				CheckPerformer(false);
				return true;
			}
			++Phase;
			NextTime = Now + 0.12;
			NextFrame = GFrameCounter + 2;
			return false;
		}

	private:
		void CheckPerformer(bool bFirstFrame)
		{
			UWorld* World = Camera->GetWorld();
			AStudioMetaHuman* Performer = nullptr;
			int32 Count = 0;
			for (TActorIterator<AStudioMetaHuman> It(World); It; ++It)
			{
				Performer = *It;
				++Count;
			}
			Test.TestEqual(TEXT("Studio contains one MetaHuman character"), Count, 1);
			if (!Performer) return;
			Test.TestEqual(TEXT("Performer is an instance of the studio Blueprint"), Performer->GetClass()->GetPathName(),
				FString(TEXT("/Game/Studio/BP_StudioMetaHuman.BP_StudioMetaHuman_C")));
			if (World->WorldType == EWorldType::Game)
			{
				Test.TestTrue(TEXT("Performer was loaded from the studio map"), Performer->HasAnyFlags(RF_WasLoaded));
			}

			AActor* Stage = nullptr;
			for (TActorIterator<AActor> It(World); It; ++It)
			{
				if (It->ActorHasTag(TEXT("MocapStage")))
				{
					Stage = *It;
					break;
				}
			}
			if (!Test.TestNotNull(TEXT("Studio has a marked performer position"), Stage)) return;
			const UCapsuleComponent* Capsule = Performer->GetCapsuleComponent();
			const FVector CapsuleBase = Capsule->GetComponentLocation() - Capsule->GetUpVector() * Capsule->GetScaledCapsuleHalfHeight();
			Test.TestTrue(TEXT("Character capsule stands on the capture mark"), CapsuleBase.Equals(Stage->GetActorLocation(), 1.0));
			Test.TestTrue(TEXT("Torso capsule provides character collision"), Capsule->IsCollisionEnabled());
			Test.TestFalse(TEXT("Performer is visible in game"), Performer->IsHidden());
			UPoseableMeshComponent* Body = Performer->FindComponentByClass<UPoseableMeshComponent>();
			if (!Test.TestNotNull(TEXT("Performer has a poseable body"), Body)) return;
			Test.TestTrue(TEXT("Character mesh rests at the bottom of its capsule"), Body->GetComponentLocation().Equals(CapsuleBase, 1.0));
			Test.TestTrue(TEXT("Identity template body is visible"), Body->IsRegistered() && Body->IsVisible() && !Body->bHiddenInGame &&
				GetPathNameSafe(Body->GetSkinnedAsset()) == TEXT("/MetaHumanCharacter/Body/IdentityTemplate/SKM_Body.SKM_Body"));
			TInlineComponentArray<USkeletalMeshComponent*> Meshes(Performer);
			const bool bHasFace = Meshes.ContainsByPredicate([](const USkeletalMeshComponent* Mesh)
			{
				return Mesh->IsRegistered() && Mesh->IsVisible() && !Mesh->bHiddenInGame &&
					GetPathNameSafe(Mesh->GetSkinnedAsset()) == TEXT("/MetaHumanCharacter/Face/SKM_Face.SKM_Face");
			});
			Test.TestTrue(TEXT("MetaHuman face is present and visible"), bHasFace);

			const FVector LeftShoulder = Body->GetBoneLocation(TEXT("upperarm_l"));
			const FVector RightShoulder = Body->GetBoneLocation(TEXT("upperarm_r"));
			const FVector Facing = FVector::CrossProduct(FVector::UpVector, LeftShoulder - RightShoulder).GetSafeNormal();
			Test.TestTrue(TEXT("Performer faces the stage direction"), FVector::DotProduct(Facing, Stage->GetActorForwardVector()) > 0.95);
			const FVector Left = (LeftShoulder - RightShoulder).GetSafeNormal2D();
			const FVector LeftHand = Body->GetBoneLocation(TEXT("hand_l"));
			const FVector RightHand = Body->GetBoneLocation(TEXT("hand_r"));
			const auto CheckArm = [this](FString Side, FVector Shoulder, FVector Elbow, FVector Hand, FVector Outward)
			{
				Test.TestTrue(Side + TEXT(" arm extends horizontally outward in a T-pose"),
					FVector::DotProduct((Elbow - Shoulder).GetSafeNormal(), Outward) > 0.97 &&
					FVector::DotProduct((Hand - Elbow).GetSafeNormal(), Outward) > 0.97 &&
					FVector::DotProduct(Hand - Shoulder, Outward) > 40.0);
			};
			CheckArm(TEXT("Left"), LeftShoulder, Body->GetBoneLocation(TEXT("lowerarm_l")), LeftHand, Left);
			CheckArm(TEXT("Right"), RightShoulder, Body->GetBoneLocation(TEXT("lowerarm_r")), RightHand, -Left);
			if (bFirstFrame)
			{
				OriginalPerformer = Performer;
				OriginalLeftHand = LeftHand;
				OriginalRightHand = RightHand;
			}
			else
			{
				Test.TestTrue(TEXT("Camera controls leave the performer and pose in place"), Performer == OriginalPerformer.Get() &&
					LeftHand.Equals(OriginalLeftHand, 0.1) && RightHand.Equals(OriginalRightHand, 0.1));
			}
		}

		FAutomationTestBase& Test;
		TWeakObjectPtr<AStudioMetaHuman> OriginalPerformer;
		FVector OriginalLeftHand = FVector::ZeroVector;
		FVector OriginalRightHand = FVector::ZeroVector;
		TWeakObjectPtr<AMoCapSandboxPlayerController> Controller;
		TWeakObjectPtr<AStudioCameraPawn> Camera;
		FTransform Origin;
		const double Started = FPlatformTime::Seconds();
		double NextTime = 0;
		uint64 NextFrame = 0;
		int32 Phase = 0;
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FStudioControlsTest, "MoCapSandbox.Studio.Controls",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FStudioControlsTest::RunTest(const FString&)
{
	AddCommand(new FCheckStudioControls(*this));
	return true;
}

#endif
