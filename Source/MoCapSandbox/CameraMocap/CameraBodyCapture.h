#pragma once

#include "CoreMinimal.h"

struct FCameraBodyFrame
{
	TArray<FVector> Points; // Hip-relative camera coordinates in metres.
	TArray<float> Visibility;
	uint32 Sequence = 0;
	uint64 CaptureMicros = 0;
	bool bTracked = false;
	TArray<FVector2D> ImagePoints; // Original video pixels (X right, Y down).
	uint32 PlaybackPass = 0; // Increments on each successful video loop, even if Poll skips frames.
};

/** Owns one native video input and one inference worker. Poll on the game thread. */
class FCameraBodyCapture
{
public:
	static TSharedPtr<FCameraBodyCapture> Start(const FString& VideoPath, int32 CameraIndex, bool bLoop, FString& OutError);
	~FCameraBodyCapture();
	bool Poll(FCameraBodyFrame& OutFrame);

private:
	FCameraBodyCapture();
	struct FImpl;
	TUniquePtr<FImpl> Impl;
};
