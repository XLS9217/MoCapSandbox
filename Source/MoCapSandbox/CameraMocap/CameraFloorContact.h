#pragma once

#include "CoreMinimal.h"

struct FCameraBodyFrame;

/** Estimates airborne clearance above the last observed support in a fixed camera view. */
class FCameraFloorContact
{
public:
	double Update(const FCameraBodyFrame& Frame);

private:
	TOptional<double> GroundY;
	double GroundHipY = 0.;
	uint64 LastContactMicros = 0;
	uint32 PlaybackPass = 0;
	uint64 LastObservationMicros = 0;
	double PreviousClearance = 0.;
};
