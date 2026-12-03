#include "StudioMetaHuman.h"

#include "Components/CapsuleComponent.h"
#include "Components/PoseableMeshComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "UObject/ConstructorHelpers.h"

AStudioMetaHuman::AStudioMetaHuman()
{
	AutoPossessAI = EAutoPossessAI::Disabled;
	constexpr float CapsuleHalfHeight = 80.f;
	GetCapsuleComponent()->InitCapsuleSize(24.f, CapsuleHalfHeight);
	GetCharacterMovement()->DefaultLandMovementMode = MOVE_None;
	GetCharacterMovement()->SetComponentTickEnabled(false);

	Body = CreateDefaultSubobject<UPoseableMeshComponent>(TEXT("Body"));
	Body->SetupAttachment(RootComponent);
	Body->SetRelativeLocation(FVector(0., 0., -CapsuleHalfHeight));
	Body->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	static ConstructorHelpers::FObjectFinder<USkeletalMesh> BodyAsset(
		TEXT("/MetaHumanCharacter/Body/IdentityTemplate/SKM_Body.SKM_Body"));
	Body->SetSkinnedAssetAndUpdate(BodyAsset.Object);

	// Use the character's inherited skeletal mesh for the MetaHuman's separate face.
	GetMesh()->SetupAttachment(Body);
	// The lower edge of the identity face includes the collar. Seat it inside the torso.
	GetMesh()->SetRelativeLocation(FVector(0., 0., -2.5));
	static ConstructorHelpers::FObjectFinder<USkeletalMesh> FaceAsset(
		TEXT("/MetaHumanCharacter/Face/SKM_Face.SKM_Face"));
	GetMesh()->SetSkinnedAssetAndUpdate(FaceAsset.Object);
	GetMesh()->SetCollisionEnabled(ECollisionEnabled::NoCollision);
}

void AStudioMetaHuman::PostRegisterAllComponents()
{
	Super::PostRegisterAllComponents();
	RestoreStudioPose();
}

bool AStudioMetaHuman::FollowCapturePose(UPoseableMeshComponent* Source)
{
	if (Source->GetSkinnedAsset() != Body->GetSkinnedAsset()) return false;
	Body->SetLeaderPoseComponent(Source);
	GetMesh()->SetLeaderPoseComponent(Source);
	return true;
}

void AStudioMetaHuman::RestoreStudioPose()
{
	if (Body && Body->LeaderPoseComponent.IsValid()) Body->SetLeaderPoseComponent(nullptr);
	if (!Body || !Body->IsRegistered() || Body->BoneSpaceTransforms.IsEmpty()) return;

	constexpr auto Space = EBoneSpaces::ComponentSpace;
	const FVector Left = (Body->GetBoneLocationByName(TEXT("upperarm_l"), Space) -
		Body->GetBoneLocationByName(TEXT("upperarm_r"), Space)).GetSafeNormal2D();
	const FVector Forward = FVector::CrossProduct(FVector::UpVector, Left);
	Body->SetRelativeRotation(FRotator(0., -Forward.Rotation().Yaw, 0.));

	// Work from the shoulder out so each child inherits its parent's corrected rotation.
	const auto Aim = [this](FName Bone, FName Child, const FVector& Direction)
	{
		constexpr auto BoneSpace = EBoneSpaces::ComponentSpace;
		FTransform Transform = Body->GetBoneTransformByName(Bone, BoneSpace);
		const FVector Segment = Body->GetBoneLocationByName(Child, BoneSpace) - Transform.GetLocation();
		Transform.SetRotation((FQuat::FindBetweenNormals(Segment.GetSafeNormal(), Direction) * Transform.GetRotation()).GetNormalized());
		Body->SetBoneTransformByName(Bone, Transform, BoneSpace);
	};
	Aim(TEXT("upperarm_l"), TEXT("lowerarm_l"), Left);
	Aim(TEXT("lowerarm_l"), TEXT("hand_l"), Left);
	Aim(TEXT("hand_l"), TEXT("middle_01_l"), Left);
	Aim(TEXT("upperarm_r"), TEXT("lowerarm_r"), -Left);
	Aim(TEXT("lowerarm_r"), TEXT("hand_r"), -Left);
	Aim(TEXT("hand_r"), TEXT("middle_01_r"), -Left);
	Body->RefreshBoneTransforms();
	GetMesh()->SetLeaderPoseComponent(Body);
}
