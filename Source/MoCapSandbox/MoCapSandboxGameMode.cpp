#include "MoCapSandboxGameMode.h"

#include "MoCapSandboxPlayerController.h"
#include "Studio/StudioCameraPawn.h"

AMoCapSandboxGameMode::AMoCapSandboxGameMode()
{
	DefaultPawnClass = AStudioCameraPawn::StaticClass();
	PlayerControllerClass = AMoCapSandboxPlayerController::StaticClass();
	HUDClass = nullptr;
}
