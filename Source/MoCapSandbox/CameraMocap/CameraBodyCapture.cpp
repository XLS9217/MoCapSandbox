#include "CameraMocap/CameraBodyCapture.h"

#include "CameraMocap/CameraBodyInference.h"
#include "HAL/Event.h"
#include "HAL/PlatformProcess.h"
#include "HAL/Runnable.h"
#include "HAL/RunnableThread.h"
#include "Misc/DateTime.h"
#include "Misc/Paths.h"
#include "Misc/ScopeLock.h"

#if WITH_OPENCV
#include "PreOpenCVHeaders.h"
#include <opencv2/core.hpp>
#include <opencv2/videoio.hpp>
#include "PostOpenCVHeaders.h"
#endif

DEFINE_LOG_CATEGORY_STATIC(LogCameraBodyCapture, Log, All);

namespace
{
	uint64 CaptureTimeMicros()
	{
		static const int64 EpochTicks = FDateTime(1970, 1, 1).GetTicks();
		return (FDateTime::UtcNow().GetTicks() - EpochTicks) / ETimespan::TicksPerMicrosecond;
	}
}

struct FCameraBodyCapture::FImpl final : FRunnable
{
	FString VideoPath;
	int32 CameraIndex = 0;
	bool bLoop = false;
	FCameraBodyInference Inference;
	TUniquePtr<FRunnableThread> Thread;
	FEvent* StopEvent = FPlatformProcess::GetSynchEventFromPool(true);
	TAtomic<bool> bStopping{false};
	FCriticalSection FrameLock;
	TOptional<FCameraBodyFrame> Latest;
	uint32 NextSequence = 0;
	uint32 PlaybackPass = 0;

	~FImpl()
	{
		Stop();
		if (Thread)
		{
			Thread->WaitForCompletion();
			Thread.Reset();
		}
		FPlatformProcess::ReturnSynchEventToPool(StopEvent);
	}

	void Stop() override
	{
		bStopping.Store(true);
		StopEvent->Trigger();
	}

	void Publish(FCameraBodyFrame&& Frame)
	{
		Frame.Sequence = NextSequence++;
		Frame.PlaybackPass = PlaybackPass;
		FScopeLock Lock(&FrameLock);
		Latest.Emplace(MoveTemp(Frame));
	}

	void PublishLoss()
	{
		FCameraBodyFrame Frame;
		Frame.CaptureMicros = CaptureTimeMicros();
		Publish(MoveTemp(Frame));
	}

	uint32 Run() override
	{
#if WITH_OPENCV
		const bool bVideo = !VideoPath.IsEmpty();
		const FString SourceName = bVideo ? VideoPath : FString::Printf(TEXT("webcam %d"), CameraIndex);
		cv::VideoCapture Capture;
		auto Open = [&]()
		{
			return bVideo ? Capture.open(TCHAR_TO_UTF8(*VideoPath)) : Capture.open(CameraIndex);
		};
		if (!Open())
		{
			UE_LOG(LogCameraBodyCapture, Error, TEXT("Could not open %s."), *SourceName);
			PublishLoss();
			return 1;
		}
		const double Fps = Capture.get(cv::CAP_PROP_FPS);
		const double FrameInterval = 1.0 / ((FMath::IsFinite(Fps) && Fps > 0.0) ? Fps : 30.0);
		UE_LOG(LogCameraBodyCapture, Display, TEXT("Opened %s for native body capture."), *SourceName);
		cv::Mat Image;
		bool bReadInPass = false;
		while (!bStopping.Load())
		{
			const double Started = FPlatformTime::Seconds();
			if (!Capture.read(Image) || Image.empty())
			{
				PublishLoss();
				if (bVideo && bLoop && bReadInPass)
				{
					Capture.release();
					if (!Open())
					{
						UE_LOG(LogCameraBodyCapture, Error, TEXT("Could not reopen %s."), *SourceName);
						return 1;
					}
					bReadInPass = false;
					++PlaybackPass;
					continue;
				}
				if (!bVideo || !bReadInPass)
				{
					UE_LOG(LogCameraBodyCapture, Error, TEXT("%s stopped delivering video frames."), *SourceName);
					return 1;
				}
				UE_LOG(LogCameraBodyCapture, Display, TEXT("Reached the end of %s."), *SourceName);
				break;
			}
			bReadInPass = true;
			FCameraBodyFrame Frame;
			Frame.CaptureMicros = CaptureTimeMicros();
			FString Error;
			if (Image.depth() != CV_8U || Image.step[0] > MAX_int32)
			{
				Error = TEXT("Expected 8-bit camera pixels with a 32-bit row stride.");
			}
			else
			{
				Frame.bTracked = Inference.Track(Image.data, Image.cols, Image.rows, static_cast<int32>(Image.step[0]),
					Image.channels(), Frame.Points, Frame.Visibility, Error, &Frame.ImagePoints);
			}
			Publish(MoveTemp(Frame));
			if (!Error.IsEmpty())
			{
				UE_LOG(LogCameraBodyCapture, Error, TEXT("%s: %s"), *SourceName, *Error);
				return 1;
			}
			// Camera reads follow the device. A file needs a playback clock.
			if (bVideo)
			{
				const double Remaining = FrameInterval - (FPlatformTime::Seconds() - Started);
				if (Remaining > 0.0)
				{
					StopEvent->Wait(FTimespan::FromSeconds(Remaining));
				}
			}
		}
#endif
		return 0;
	}
};

FCameraBodyCapture::FCameraBodyCapture() : Impl(MakeUnique<FImpl>()) {}
FCameraBodyCapture::~FCameraBodyCapture() = default;

TSharedPtr<FCameraBodyCapture> FCameraBodyCapture::Start(const FString& VideoPath, int32 CameraIndex, bool bLoop, FString& OutError)
{
	check(IsInGameThread());
	OutError.Reset();
#if WITH_OPENCV
	FString ResolvedPath;
	if (!VideoPath.IsEmpty())
	{
		const FString ProjectRoot = FPaths::ConvertRelativePathToFull(FPaths::ProjectDir());
		ResolvedPath = FPaths::ConvertRelativePathToFull(ProjectRoot, VideoPath);
		if (!FPaths::FileExists(ResolvedPath))
		{
			OutError = TEXT("Video file not found: ") + ResolvedPath;
			return nullptr;
		}
	}
	else if (CameraIndex < 0)
	{
		OutError = TEXT("Camera index must be nonnegative.");
		return nullptr;
	}
	TSharedPtr<FCameraBodyCapture> Capture = MakeShareable(new FCameraBodyCapture());
	FImpl& Impl = *Capture->Impl;
	if (!Impl.Inference.Initialize(OutError))
	{
		return nullptr;
	}
	Impl.VideoPath = MoveTemp(ResolvedPath);
	Impl.CameraIndex = CameraIndex;
	Impl.bLoop = bLoop;
	Impl.Thread.Reset(FRunnableThread::Create(&Impl, TEXT("CameraBodyCapture")));
	if (!Impl.Thread)
	{
		OutError = TEXT("Could not start the camera capture worker.");
		return nullptr;
	}
	return Capture;
#else
	OutError = TEXT("Native camera capture requires Unreal's OpenCV plugin on this platform.");
	return nullptr;
#endif
}

bool FCameraBodyCapture::Poll(FCameraBodyFrame& OutFrame)
{
	FScopeLock Lock(&Impl->FrameLock);
	if (!Impl->Latest.IsSet()) return false;
	OutFrame = MoveTemp(Impl->Latest.GetValue());
	Impl->Latest.Reset();
	return true;
}
