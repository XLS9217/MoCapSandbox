#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Character.h"
#include "StudioMetaHuman.generated.h"

class UPoseableMeshComponent;

/** A stationary MetaHuman with the base of its character capsule at the capture mark. */
UCLASS(Blueprintable)
class MOCAPSANDBOX_API AStudioMetaHuman : public ACharacter
{
	GENERATED_BODY()

public:
	AStudioMetaHuman();
	virtual void PostRegisterAllComponents() override;
	bool FollowCapturePose(UPoseableMeshComponent* Source);
	void RestoreStudioPose();

private:
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "MetaHuman", meta = (AllowPrivateAccess = "true"))
	TObjectPtr<UPoseableMeshComponent> Body;
};
