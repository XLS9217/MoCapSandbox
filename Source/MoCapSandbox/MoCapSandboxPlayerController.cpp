#include "MoCapSandboxPlayerController.h"

#include "Engine/GameViewportClient.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerInput.h"
#include "InputCoreTypes.h"

void AMoCapSandboxPlayerController::BeginPlay()
{
	Super::BeginPlay();
	if (!IsLocalPlayerController()) return;
	bShowMouseCursor = true;
	if (UGameViewportClient* Viewport = GetWorld()->GetGameViewport())
	{
		PreviousCaptureMode = Viewport->GetMouseCaptureMode();
		Viewport->SetMouseCaptureMode(EMouseCaptureMode::CaptureDuringRightMouseDown);
	}
}

void AMoCapSandboxPlayerController::EndPlay(const EEndPlayReason::Type Reason)
{
	if (PreviousCaptureMode.IsSet())
	{
		if (UGameViewportClient* Viewport = GetWorld()->GetGameViewport())
		{
			Viewport->SetMouseCaptureMode(PreviousCaptureMode.GetValue());
		}
	}
	Super::EndPlay(Reason);
}

void AMoCapSandboxPlayerController::PlayerTick(float DeltaTime)
{
	Super::PlayerTick(DeltaTime);
	APawn* Camera = GetPawn();
	if (!Camera || !IsLocalPlayerController() || !PlayerInput || !IsInputKeyDown(EKeys::RightMouseButton)) return;

	const float Wheel = GetInputAnalogKeyState(EKeys::MouseWheelAxis);
	FlightSpeed = FMath::Clamp(FlightSpeed * FMath::Pow(1.4f, Wheel), 40.f, 5000.f);
	FRotator Rotation = GetControlRotation().GetNormalized();
	Rotation.Yaw += PlayerInput->GetRawKeyValue(EKeys::MouseX) * 0.15;
	Rotation.Pitch = FMath::Clamp(Rotation.Pitch + PlayerInput->GetRawKeyValue(EKeys::MouseY) * 0.15, -89., 89.);
	const FRotationMatrix Axes(Rotation);
	const FVector Travel =
		Axes.GetUnitAxis(EAxis::X) * (int32(IsInputKeyDown(EKeys::W)) - int32(IsInputKeyDown(EKeys::S))) +
		Axes.GetUnitAxis(EAxis::Y) * (int32(IsInputKeyDown(EKeys::D)) - int32(IsInputKeyDown(EKeys::A))) +
		FVector::UpVector * (int32(IsInputKeyDown(EKeys::E)) - int32(IsInputKeyDown(EKeys::Q)));
	SetControlRotation(Rotation);
	Camera->SetActorLocationAndRotation(Camera->GetActorLocation() + Travel.GetSafeNormal() * FlightSpeed * DeltaTime, Rotation);
}
