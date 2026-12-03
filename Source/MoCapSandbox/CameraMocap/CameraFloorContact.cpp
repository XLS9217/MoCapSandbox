#include "CameraFloorContact.h"
#include "CameraBodyCapture.h"

double FCameraFloorContact::Update(const FCameraBodyFrame& Frame)
{
	if (Frame.PlaybackPass != PlaybackPass || !Frame.bTracked)
	{
		*this = FCameraFloorContact();
		PlaybackPass = Frame.PlaybackPass;
	}
	if (!Frame.bTracked || Frame.ImagePoints.Num() != 33 || Frame.Visibility.Num() != 33 || Frame.Points.Num() != 33)
		return 0.;

	const auto Visible = [&Frame](int32 I) { return Frame.Visibility[I] >= 0.5f; };
	if (!Visible(23) || !Visible(24) || !(Visible(29) || Visible(31)) || !(Visible(30) || Visible(32)))
	{
		GroundY.Reset();
		PreviousClearance = 0.;
		return 0.;
	}

	// Estimate pixels per centimetre from the visible projections of the torso and legs.
	// Summing several segments avoids an unstable scale when one limb points at the camera.
	double Pixels = 0., Centimetres = 0.;
	for (const FIntPoint Segment : {FIntPoint(11,23), FIntPoint(12,24), FIntPoint(23,25),
		FIntPoint(24,26), FIntPoint(25,27), FIntPoint(26,28)})
	{
		if (!Visible(Segment.X) || !Visible(Segment.Y)) continue;
		Pixels += FVector2D::Distance(Frame.ImagePoints[Segment.X], Frame.ImagePoints[Segment.Y]);
		Centimetres += 100. * (Frame.Points[Segment.X] - Frame.Points[Segment.Y]).Size2D();
	}
	if (Pixels < 1. || Centimetres < 10.) return 0.;

	const double CmPerPixel = Centimetres / Pixels;
	const double HipY = 0.5 * (Frame.ImagePoints[23].Y + Frame.ImagePoints[24].Y);
	const auto LowestPixel = [&](std::initializer_list<int32> Landmarks)
	{
		double Y = -DBL_MAX;
		for (const int32 I : Landmarks)
			if (Visible(I)) Y = FMath::Max(Y, Frame.ImagePoints[I].Y);
		return Y;
	};
	const double FeetY = LowestPixel({29, 30, 31, 32});
	const double HandsY = LowestPixel({15, 16, 19, 20});
	const double KneesY = LowestPixel({25, 26});
	const double SupportY = FMath::Max3(FeetY, HandsY, KneesY);
	// During a six-step the whole support line can move in the image as the dancer turns.
	// Air time inferred from feet is only meaningful while hands and knees are above them.
	const bool bFootSupport = FeetY - FMath::Max(HandsY, KneesY) > 6. / CmPerPixel;

	const double Rise = GroundY.IsSet() ? (GroundY.GetValue() - SupportY) * CmPerPixel : 0.;
	const double HipRise = (GroundHipY - HipY) * CmPerPixel;
	const bool bRecentContact = Frame.CaptureMicros >= LastContactMicros &&
		Frame.CaptureMicros - LastContactMicros < 1200000;
	const double Elapsed = (double(Frame.CaptureMicros) - double(LastObservationMicros)) / 1.e6;
	LastObservationMicros = Frame.CaptureMicros;
	// A cut, a changed subject or a recovered ankle may jump across the image in one frame.
	// Re-establish the floor when that change exceeds plausible vertical motion.
	const bool bContinuous = Elapsed > 0. && Elapsed <= 0.25 && Rise - PreviousClearance <= 3. + 600. * Elapsed;
	const bool bWasAirborne = PreviousClearance > 0.;
	if (bFootSupport && bContinuous && bRecentContact && Rise > (bWasAirborne ? 2. : 4.) && (bWasAirborne || HipRise > 1.))
	{
		PreviousClearance = Rise;
		return Rise;
	}

	// Allow small changes to the support line as the performer moves towards the camera.
	GroundY = GroundY.IsSet() && FMath::Abs(Rise) < 4. ? FMath::Lerp(GroundY.GetValue(), SupportY, 0.2) : SupportY;
	GroundHipY = HipY;
	LastContactMicros = Frame.CaptureMicros;
	PreviousClearance = 0.;
	return 0.;
}
