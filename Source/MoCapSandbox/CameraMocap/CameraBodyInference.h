#pragma once

#include "CoreMinimal.h"

/** Single-performer body tracker. Initialize on the game thread, then track serially on a capture worker. */
class FCameraBodyInference
{
public:
	FCameraBodyInference();
	~FCameraBodyInference();

	bool Initialize(FString& OutError);

	/** Supply top-down BGR or BGRA rows. A missing pose returns false with an empty error.
	 *  Output is MediaPipe's 33 hip-relative points in metres, with image-right X, image-down Y and forward Z away from the camera.
	 *  Optional image landmarks are in pixels relative to the original frame's top-left corner.
	 */
	bool Track(const uint8* Data, int32 Width, int32 Height, int32 Stride, int32 Channels,
		TArray<FVector>& OutPointsMeters, TArray<float>& OutVisibility, FString& OutError,
		TArray<FVector2D>* OutImagePoints = nullptr);

private:
	struct FImpl;
	TUniquePtr<FImpl> Impl;
};
