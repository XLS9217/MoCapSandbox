#pragma once

#include "CoreMinimal.h"
#include "GameFramework/PlayerController.h"
#include "MoCapSandboxPlayerController.generated.h"

/** Fly the studio camera with RMB + WASD/QE, or park it by releasing RMB. */
UCLASS()
class MOCAPSANDBOX_API AMoCapSandboxPlayerController : public APlayerController
{
	GENERATED_BODY()

protected:
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;
	virtual void PlayerTick(float DeltaTime) override;

private:
	TOptional<EMouseCaptureMode> PreviousCaptureMode;
	float FlightSpeed = 500.f;
};
