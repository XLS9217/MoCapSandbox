#include "Studio/StudioCameraPawn.h"

#include "Camera/CameraComponent.h"

AStudioCameraPawn::AStudioCameraPawn()
{
	UCameraComponent* Camera = CreateDefaultSubobject<UCameraComponent>(TEXT("Camera"));
	Camera->bConstrainAspectRatio = false;
	SetRootComponent(Camera);
	bUseControllerRotationPitch = true;
	bUseControllerRotationYaw = true;
	SetActorEnableCollision(false);
}
