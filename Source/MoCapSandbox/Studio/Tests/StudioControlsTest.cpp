#if WITH_DEV_AUTOMATION_TESTS

#include "MoCapSandboxGameMode.h"
#include "MoCapSandboxPlayerController.h"
#include "Studio/StudioCameraPawn.h"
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
				Test.TestTrue(TEXT("Releasing RMB parks the camera"), Current.Equals(Origin, 0.01));
				return true;
			}
			++Phase;
			NextTime = Now + 0.12;
			NextFrame = GFrameCounter + 2;
			return false;
		}

	private:
		FAutomationTestBase& Test;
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
