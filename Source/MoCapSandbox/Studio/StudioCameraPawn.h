#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Pawn.h"
#include "StudioCameraPawn.generated.h"

/** The studio operator's viewpoint. Starts at the level's Player Start. */
UCLASS()
class MOCAPSANDBOX_API AStudioCameraPawn : public APawn
{
	GENERATED_BODY()

public:
	AStudioCameraPawn();
};
