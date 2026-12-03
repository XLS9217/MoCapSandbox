#if WITH_DEV_AUTOMATION_TESTS

#include "CameraMocap/CameraMocapPreview.h"
#include "Studio/StudioMetaHuman.h"
#include "Components/PoseableMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/SkeletalMesh.h"
#include "EngineUtils.h"
#include "Misc/AutomationTest.h"
#include "Misc/CommandLine.h"

namespace
{
	class FCheckRenderedFootContact : public IAutomationLatentCommand
	{
	public:
		explicit FCheckRenderedFootContact(FAutomationTestBase& InTest) : Test(InTest) {}

		bool Update() override
		{
			if (FPlatformTime::Seconds() > Deadline)
			{
				Test.AddError(TEXT("Grounding test timed out waiting for a complete pass of a looping native clip."));
				return true;
			}
			if (!Source.IsValid())
			{
				for (const FWorldContext& Context : GEngine->GetWorldContexts())
				{
					if (!Context.World() || !Context.World()->IsGameWorld()) continue;
					Source = ACameraMocapPreview::FindInWorld(Context.World());
					if (Source.IsValid()) break;
				}
				if (!Source.IsValid()) return false;
				Body = Source->FindComponentByClass<UPoseableMeshComponent>();
				if (Body.IsValid() && !Body->IsVisible())
				{
					UPoseableMeshComponent* Driver = Body.Get();
					Body.Reset();
					for (TActorIterator<AStudioMetaHuman> Actor(Source->GetWorld()); Actor; ++Actor)
					{
						auto* Candidate = Actor->FindComponentByClass<UPoseableMeshComponent>();
						if (Candidate && !Actor->IsHidden() && Candidate->IsVisible() && Candidate->LeaderPoseComponent.Get() == Driver)
						{
							Body = Candidate;
							break;
						}
					}
				}
				const USkeletalMesh* Mesh = Body.IsValid() ? Cast<USkeletalMesh>(Body->GetSkinnedAsset()) : nullptr;
				if (!Test.TestNotNull(TEXT("Preview renders a skeletal mesh"), Mesh)) return true;
				TOptional<double> StageZ;
				for (TActorIterator<AActor> Actor(Source->GetWorld()); Actor; ++Actor)
				{
					if (Actor->ActorHasTag(TEXT("MocapStage"))) { StageZ = Actor->GetActorLocation().Z; break; }
				}
				if (!Test.TestTrue(TEXT("Studio floor marker is present"), StageZ.IsSet())) return true;
				FloorZ = StageZ.GetValue();
				const auto& Rig = Mesh->GetRefSkeleton();
				for (FName Name : {FName(TEXT("foot_l")), FName(TEXT("foot_r")), FName(TEXT("ball_l")), FName(TEXT("ball_r"))})
				{
					const int32 Index = Rig.FindBoneIndex(Name);
					if (!Test.TestTrue(*FString::Printf(TEXT("Found sole bone %s"), *Name.ToString()), Index != INDEX_NONE)) return true;
					const FTransform Rest = Rig.GetBoneAbsoluteTransform(Index);
					FVector Sole = Rest.GetLocation();
					Sole.Z = 0.;
					Soles.Add({Index, Rest.InverseTransformPosition(Sole)});
				}
				MeasurementPass = Source->GetPlaybackPass() + 1;
			}
			// Automation may start midway through playback. Observe one whole subsequent pass.
			if (Source->GetPlaybackPass() < MeasurementPass) return false;
			if (Source->GetPlaybackPass() > MeasurementPass)
			{
				const uint32 Captures = FirstSequence.IsSet() ? Source->GetCaptureSequence() - FirstSequence.GetValue() : 0;
				Test.AddInfo(FString::Printf(TEXT("%d tracked poses from %u capture frames, %d grounded, lowest sole range %.2f to %.2f cm."),
					Samples, Captures, Contacts, Samples ? MinHeight : 0., Samples ? MaxHeight : 0.));
				Test.TestTrue(TEXT("Tracked poses cover most of the clip"), Captures > 0 && 2 * Samples > int32(Captures));
				Test.TestTrue(TEXT("At least one tracked pose touches the floor"), Contacts > 0);
				Test.TestTrue(TEXT("Soles stay within 1 cm of or above the studio floor"), MinHeight >= -1.);
				if (FParse::Param(FCommandLine::Get(), TEXT("MocapExpectFlight")))
					Test.TestTrue(TEXT("Both feet leave the floor and subsequently land"), bLanded);
				return true;
			}

			if (!FirstSequence.IsSet()) FirstSequence = Source->GetCaptureSequence();
			uint64 CaptureTime = 0;
			uint32 Sequence = 0;
			if (!Source->GetCameraFrame(Points, Visibility, Sequence, CaptureTime) || LastSequence == Sequence)
				return false;
			LastSequence = Sequence;
			double Lowest = DBL_MAX;
			for (const FSole& Sole : Soles)
			{
				const double Height = Body->GetBoneTransform(Sole.Index).TransformPosition(Sole.LocalOffset).Z - FloorZ;
				if (!Test.TestTrue(TEXT("Rendered sole height is finite"), FMath::IsFinite(Height))) return true;
				Lowest = FMath::Min(Lowest, Height);
			}
			++Samples;
			MinHeight = FMath::Min(MinHeight, Lowest);
			MaxHeight = FMath::Max(MaxHeight, Lowest);
			if (FMath::Abs(Lowest) <= 1.)
			{
				++Contacts;
				bLanded |= bSawFlight;
			}
			bSawFlight |= Lowest > 4.;
			return false;
		}

	private:
		struct FSole { int32 Index; FVector LocalOffset; };
		FAutomationTestBase& Test;
		TWeakObjectPtr<ACameraMocapPreview> Source;
		TWeakObjectPtr<UPoseableMeshComponent> Body;
		TArray<FSole> Soles;
		TArray<FVector> Points;
		TArray<float> Visibility;
		uint32 LastSequence = MAX_uint32;
		TOptional<uint32> FirstSequence;
		uint32 MeasurementPass = 0;
		int32 Samples = 0, Contacts = 0;
		bool bSawFlight = false, bLanded = false;
		double MinHeight = DBL_MAX, MaxHeight = -DBL_MAX, FloorZ = 0.;
		const double Deadline = FPlatformTime::Seconds() + 90.;
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCameraGroundingTest, "MoCapSandbox.Camera.Grounding",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::ProductFilter)

bool FCameraGroundingTest::RunTest(const FString&)
{
	AddCommand(new FCheckRenderedFootContact(*this));
	return true;
}

#endif
