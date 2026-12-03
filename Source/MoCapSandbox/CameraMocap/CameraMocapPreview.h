#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "Subsystems/WorldSubsystem.h"
#include "CameraFloorContact.h"
#include "CameraMocapPreview.generated.h"

class UPoseableMeshComponent;
class USkeletalMesh;
class FSocket;
class FInternetAddr;
class FCameraMocapLiveSource;
class FCameraBodyCapture;
class AStudioMetaHuman;

/** Optional standalone preview. Place in a level or run mocap.Start in PIE. */
UCLASS()
class MOCAPSANDBOX_API ACameraMocapPreview : public AActor
{
	GENERATED_BODY()

public:
	ACameraMocapPreview();
	virtual void Tick(float DeltaSeconds) override;
	void ReportStatus() const;
	void FaceDirection(FVector WorldDirection);
	void SetBodyMesh(USkeletalMesh* InMesh) { BodyMesh = InMesh; }
	void SetInput(const FString& InInput, FName InSubject) { Input = InInput; Subject = InSubject; }
	static ACameraMocapPreview* FindInWorld(UWorld* World);
	uint32 GetTrackingGeneration() const { return LiveTrackingGeneration; }
	uint64 GetAppliedLiveLinkFrames() const { return LiveApplied; }
	uint32 GetPlaybackPass() const { return LastPlaybackPass; }
	uint32 GetCaptureSequence() const { return Sequence; }
	FName GetInputSubjectName() const { return Subject; }
	bool GetCameraFrame(TArray<FVector>& OutPointsMeters, TArray<float>& OutVisibility,
		uint32& OutSequence, uint64& OutCaptureMicros) const;

protected:
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;

	/** Uses this mesh's bind pose and Manny-compatible body bone names. */
	UPROPERTY(EditAnywhere, Category="Camera Mocap")
	TObjectPtr<USkeletalMesh> BodyMesh;

	/** camera:<index>, video:<project-relative or absolute path>, udp or subject:<name>. */
	UPROPERTY(EditAnywhere, Category="Camera Mocap")
	FString Input = TEXT("camera:0");

	UPROPERTY(EditAnywhere, Category="Camera Mocap")
	FName Subject = TEXT("CameraBody");

	UPROPERTY(VisibleAnywhere, Category="Camera Mocap")
	TObjectPtr<UPoseableMeshComponent> Body;

private:
	TWeakObjectPtr<AStudioMetaHuman> StudioCharacter;
	bool bStudioCharacterCollision = false;
	bool OpenReceiver();
	bool AcceptPacket(const uint8* Bytes, int32 Size, int32 SenderPort, double Now);
	void StartInput();
	void CloseInput();
	void UpdateBodyPoint(int32 Index, const FVector& Position, float Visibility);
	void PublishPose(float DeltaSeconds);
	double GroundPose(TArray<FTransform>& LocalPose, double ClearanceCm, TFunctionRef<bool(int32)> IsVisible) const;
	bool ApplyLiveLinkPose(double Now);
	void ClearLiveLinkPose();
	void SetTracking(bool bNewTracking);
	void PublishSkeleton();

	FSocket* Socket = nullptr;
	TArray<uint8> ReceiveBuffer;
	TSharedPtr<FInternetAddr> SenderAddress;
	TSharedPtr<FCameraMocapLiveSource> LiveSource;
	TSharedPtr<FCameraBodyCapture> NativeCapture;
	TArray<FTransform> BindComponent;
	TArray<FTransform> SolvedComponent;
	TArray<FTransform> SolvedLocal;
	TArray<FName> SourceBoneNames;
	TArray<int32> SourceBoneParents;
	TArray<int32> TargetBoneIndices;
	TArray<FVector> LiveCameraPoints;
	TArray<float> LiveVisibility;
	bool bInputReady = false;
	bool bLivePose = false;
	bool bLiveTracked = false;
	uint32 LiveSequence = 0;
	uint32 LiveTrackingGeneration = 0;
	uint32 LiveProducerGeneration = 0;
	uint64 LiveCaptureMicros = 0;
	double LastLiveSample = -1;
	double LastLiveArrival = -1;
	uint64 LiveApplied = 0;
	float MaxVisibleDeltaDegrees = 0.f;
	double LivePeakPelvisDropCm = 0.;
	FVector CameraRight = FVector::RightVector;
	FVector BodyForward = FVector::ForwardVector;
	FVector BodyUp = FVector::UpVector;
	FVector Points[33]{};
	FVector CameraPoints[33]{};
	float Confidence[33]{};
	bool bTracking = false;
	bool bHaveFrame = false;
	uint32 Sequence = 0;
	uint32 TrackingGeneration = 0;
	uint64 CaptureMicros = 0;
	int32 LastSenderPort = -1;
	double LastArrival = -1;
	double NextStatsTime = 0;
	uint64 Accepted = 0;
	uint64 Rejected = 0;
	uint64 PosedFrames = 0;
	float MaxRotationDegrees = 0;
	int32 Pelvis = INDEX_NONE;
	struct FSupportPoint
	{
		int32 Bone;
		FVector LocalOffset;
		int32 Landmark;
		double Radius;
	};
	TArray<FSupportPoint> SupportPoints;
	double PelvisDropCm = 0;
	FCameraFloorContact FloorContact;
	double AirborneClearanceCm = 0.;
	uint32 LastPlaybackPass = 0;
	double PeakPelvisDropCm = 0;
};

/** Starts the preview in a game world when launched with -MocapPreview. */
UCLASS()
class UCameraMocapWorldSubsystem : public UWorldSubsystem
{
	GENERATED_BODY()
public:
	virtual void OnWorldBeginPlay(UWorld& World) override;
};
