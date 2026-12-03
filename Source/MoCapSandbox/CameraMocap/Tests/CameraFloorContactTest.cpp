#if WITH_DEV_AUTOMATION_TESTS

#include "CameraMocap/CameraBodyCapture.h"
#include "CameraMocap/CameraFloorContact.h"
#include "Misc/AutomationTest.h"

namespace
{
	// A fixed orthographic camera projects two pixels per centimetre. The hips are
	// the origin of the metric landmarks, even when the entire performer jumps.
	void ProjectLandmark(FCameraBodyFrame& Frame, int32 Index, double X, double Y, double HipRiseCm)
	{
		Frame.Points[Index] = FVector(X, Y, 0.) / 100.;
		Frame.ImagePoints[Index] = FVector2D(300. + 2. * X, 240. + 2. * (Y - HipRiseCm));
		Frame.Visibility[Index] = 1.f;
	}

	FCameraBodyFrame StandingFrame(uint64 Micros, double HipRiseCm = 0.)
	{
		FCameraBodyFrame Frame;
		Frame.bTracked = true;
		Frame.CaptureMicros = Micros;
		Frame.Points.Init(FVector::ZeroVector, 33);
		Frame.ImagePoints.Init(FVector2D::ZeroVector, 33);
		Frame.Visibility.Init(0.f, 33);
		for (int32 Side = 0; Side < 2; ++Side)
		{
			const double X = Side == 0 ? -12. : 12.;
			ProjectLandmark(Frame, 11 + Side, X, -50., HipRiseCm); // Shoulder
			ProjectLandmark(Frame, 23 + Side, X,   0., HipRiseCm); // Hip
			ProjectLandmark(Frame, 25 + Side, X,  40., HipRiseCm); // Knee
			ProjectLandmark(Frame, 27 + Side, X,  80., HipRiseCm); // Ankle
			ProjectLandmark(Frame, 29 + Side, X,  85., HipRiseCm); // Heel
			ProjectLandmark(Frame, 31 + Side, X,  85., HipRiseCm); // Toe
		}
		return Frame;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCameraFloorContactTest, "MoCapSandbox.Camera.FloorContact",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FCameraFloorContactTest::RunTest(const FString&)
{
	FCameraFloorContact Floor;
	TestEqual(TEXT("Standing establishes the floor"), Floor.Update(StandingFrame(1000000)), 0.);

	auto Step = StandingFrame(1040000);
	for (int32 Index : {25, 27, 29, 31})
	{
		const double LiftedY = Step.Points[Index].Y * 100. - 18.;
		ProjectLandmark(Step, Index, -12., LiftedY, 0.);
	}
	TestEqual(TEXT("The planted foot keeps a single-leg stance grounded"), Floor.Update(Step), 0.);
	TestEqual(TEXT("Both feet and hips rise 22 cm on takeoff"), Floor.Update(StandingFrame(1120000, 22.)), 22.);
	TestEqual(TEXT("Landing returns clearance to zero"), Floor.Update(StandingFrame(1400000)), 0.);

	auto Freeze = StandingFrame(1500000, 12.);
	// Invert the upper body and bend the legs above the hips. One wrist reaches the floor.
	for (int32 Side = 0; Side < 2; ++Side)
	{
		const double X = Side == 0 ? -12. : 12.;
		ProjectLandmark(Freeze, 11 + Side, X, 40., 12.);
		ProjectLandmark(Freeze, 25 + Side, X, -30., 12.);
		ProjectLandmark(Freeze, 27 + Side, X, -45., 12.);
		ProjectLandmark(Freeze, 29 + Side, X, -48., 12.);
		ProjectLandmark(Freeze, 31 + Side, X, -50., 12.);
	}
	ProjectLandmark(Freeze, 15, -12., 97., 12.);
	TestEqual(TEXT("A hand-supported freeze keeps clearance at zero"), Floor.Update(Freeze), 0.);

	TestEqual(TEXT("Clearance resumes when the performer leaves the floor"), Floor.Update(StandingFrame(1570000, 24.)), 24.);
	auto LoopStart = StandingFrame(1600000, 24.);
	LoopStart.PlaybackPass = 1;
	TestEqual(TEXT("A loop can establish a different floor on its first observed frame"), Floor.Update(LoopStart), 0.);
	auto SecondJump = StandingFrame(1650000, 40.);
	SecondJump.PlaybackPass = 1;
	TestEqual(TEXT("Second pass measures from its own floor"), Floor.Update(SecondJump), 16.);
	SecondJump.bTracked = false;
	TestEqual(TEXT("Tracking loss clears airborne state"), Floor.Update(SecondJump), 0.);
	SecondJump.bTracked = true;
	SecondJump.CaptureMicros += 40000;
	TestEqual(TEXT("Reacquisition recalibrates at the observed height"), Floor.Update(SecondJump), 0.);
	auto Cut = StandingFrame(SecondJump.CaptureMicros + 33000, 140.);
	Cut.PlaybackPass = SecondJump.PlaybackPass;
	TestEqual(TEXT("An abrupt cut does not turn into a one-metre jump"), Floor.Update(Cut), 0.);
	return true;
}

#endif
