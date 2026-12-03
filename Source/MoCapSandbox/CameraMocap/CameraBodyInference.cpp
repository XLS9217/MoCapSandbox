#include "CameraMocap/CameraBodyInference.h"

#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "NNE.h"
#include "NNEModelData.h"
#include "NNERuntimeGPU.h"
#include "UObject/StrongObjectPtr.h"

#if WITH_OPENCV
#include "PreOpenCVHeaders.h"
#include "opencv2/imgproc.hpp"
#include "PostOpenCVHeaders.h"
#endif

namespace CameraBodyInference
{
	using namespace UE::NNE;

	constexpr int32 DetectorSize = 224;
	constexpr int32 PoseSize = 256;
	constexpr int32 AnchorCount = 2254;
	constexpr int32 LandmarkCount = 33;

	// Bind the model's extra outputs too. The pose model also produces heatmaps and a mask.
	struct FNetwork
	{
		TSharedPtr<IModelInstanceGPU> Instance;
		TArray<float> Input;
		TArray<TArray<float>> Outputs;
		TArray<FTensorBindingCPU> OutputBindings;
		TArray<FTensorShape> Shapes;

		bool Initialize(INNERuntimeGPU& Runtime, const FString& File, const FTensorShape& Shape, FString& Error)
		{
			TArray64<uint8> Bytes;
			const FString Path = FPaths::ProjectDir() / TEXT("Model") / File;
			if (!FFileHelper::LoadFileToArray(Bytes, *Path) || Bytes.IsEmpty())
			{
				Error = TEXT("Missing body tracking model: ") + FPaths::ConvertRelativePathToFull(Path);
				return false;
			}
			TStrongObjectPtr<UNNEModelData> Data(NewObject<UNNEModelData>());
			Data->Init(TEXT("onnx"), Bytes);
			const TSharedPtr<IModelGPU> Model = Runtime.CreateModelGPU(Data.Get());
			Instance = Model ? Model->CreateModelInstanceGPU() : nullptr;
			if (!Instance)
			{
				Error = TEXT("DirectML could not create an inference session for ") + File;
				return false;
			}
			const auto Inputs = Instance->GetInputTensorDescs();
			if (Inputs.Num() != 1 || Inputs[0].GetDataType() != ENNETensorDataType::Float ||
				!Shape.IsCompatibleWith(Inputs[0].GetShape()) ||
				Instance->SetInputTensorShapes(MakeArrayView(&Shape, 1)) != EResultStatus::Ok)
			{
				Error = TEXT("Unexpected body tracking input tensor for ") + File;
				return false;
			}
			Input.SetNumUninitialized(static_cast<int32>(Shape.Volume()));
			const auto Descs = Instance->GetOutputTensorDescs();
			const auto Resolved = Instance->GetOutputTensorShapes();
			Outputs.SetNum(Descs.Num());
			for (int32 Index = 0; Index < Descs.Num(); ++Index)
			{
				if (Descs[Index].GetDataType() != ENNETensorDataType::Float ||
					(Resolved.Num() != Descs.Num() && !Descs[Index].GetShape().IsConcrete()))
				{
					Error = TEXT("Unsupported output tensor in ") + File;
					return false;
				}
				const FTensorShape OutputShape = Resolved.Num() == Descs.Num() ? Resolved[Index] :
					FTensorShape::MakeFromSymbolic(Descs[Index].GetShape());
				const uint64 Count = OutputShape.Volume();
				if (Count == 0 || Count > MAX_int32)
				{
					Error = TEXT("Invalid output dimensions in ") + File;
					return false;
				}
				Shapes.Add(OutputShape);
				Outputs[Index].SetNumUninitialized(static_cast<int32>(Count));
				OutputBindings.Add({Outputs[Index].GetData(), Count * sizeof(float)});
			}
			return true;
		}

		bool Run()
		{
			const FTensorBindingCPU Bind{Input.GetData(), static_cast<uint64>(Input.Num()) * sizeof(float)};
			return Instance->RunSync(MakeArrayView(&Bind, 1), OutputBindings) == EResultStatus::Ok;
		}

		const float* Output(const FTensorShape& Shape) const
		{
			const int32 Index = Shapes.IndexOfByKey(Shape);
			return Outputs.IsValidIndex(Index) ? Outputs[Index].GetData() : nullptr;
		}
	};
}

struct FCameraBodyInference::FImpl
{
	CameraBodyInference::FNetwork Detector;
	CameraBodyInference::FNetwork Pose;
	const float* Boxes = nullptr;
	const float* Logits = nullptr;
	const float* Landmarks = nullptr;
	const float* Presence = nullptr;
	const float* World = nullptr;
#if WITH_OPENCV
	TArray<cv::Point2f> Anchors;
	cv::Mat Resized;
	cv::Mat Crop;
	cv::Mat CropRgb;
#endif
};

FCameraBodyInference::FCameraBodyInference() = default;
FCameraBodyInference::~FCameraBodyInference() = default;

bool FCameraBodyInference::Initialize(FString& OutError)
{
	check(IsInGameThread());
	OutError.Reset();
#if WITH_OPENCV
	using namespace CameraBodyInference;
	const auto Runtime = UE::NNE::GetRuntime<INNERuntimeGPU>(TEXT("NNERuntimeORTDml"));
	if (!Runtime.IsValid())
	{
		OutError = TEXT("Body tracking needs NNERuntimeORTDml. Enable NNERuntimeORT and use DirectX 12.");
		return false;
	}
	auto State = MakeUnique<FImpl>();
	using UE::NNE::FTensorShape;
	if (!State->Detector.Initialize(*Runtime.Get(), TEXT("person_detection_mediapipe_2023mar.onnx"),
		FTensorShape::Make({1, 3, DetectorSize, DetectorSize}), OutError) ||
		!State->Pose.Initialize(*Runtime.Get(), TEXT("pose_estimation_mediapipe_2023mar.onnx"),
		FTensorShape::Make({1, PoseSize, PoseSize, 3}), OutError))
	{
		return false;
	}
	State->Boxes = State->Detector.Output(FTensorShape::Make({1, AnchorCount, 12}));
	State->Logits = State->Detector.Output(FTensorShape::Make({1, AnchorCount, 1}));
	State->Landmarks = State->Pose.Output(FTensorShape::Make({1, 195}));
	State->Presence = State->Pose.Output(FTensorShape::Make({1, 1}));
	State->World = State->Pose.Output(FTensorShape::Make({1, 117}));
	if (!State->Boxes || !State->Logits || !State->Landmarks || !State->Presence || !State->World)
	{
		OutError = TEXT("Body tracking models do not expose the expected MediaPipe outputs.");
		return false;
	}
	State->Anchors.Reserve(AnchorCount);
	for (int32 Cells : {28, 14, 7})
	{
		const int32 Copies = Cells == 7 ? 6 : 2;
		for (int32 Y = 0; Y < Cells; ++Y)
		{
			for (int32 X = 0; X < Cells; ++X)
			{
				const cv::Point2f Center((X + 0.5f) * DetectorSize / Cells, (Y + 0.5f) * DetectorSize / Cells);
				for (int32 Copy = 0; Copy < Copies; ++Copy)
				{
					State->Anchors.Add(Center);
				}
			}
		}
	}
	check(State->Anchors.Num() == AnchorCount);
	Impl = MoveTemp(State);
	return true;
#else
	OutError = TEXT("OpenCV is unavailable on this platform.");
	return false;
#endif
}

bool FCameraBodyInference::Track(const uint8* Data, int32 Width, int32 Height, int32 Stride, int32 Channels,
	TArray<FVector>& OutPointsMeters, TArray<float>& OutVisibility, FString& OutError, TArray<FVector2D>* OutImagePoints)
{
	OutPointsMeters.Reset();
	OutVisibility.Reset();
	if (OutImagePoints) OutImagePoints->Reset();
	OutError.Reset();
#if WITH_OPENCV
	using namespace CameraBodyInference;
	if (!Impl || !Data || Width <= 0 || Height <= 0 || (Channels != 3 && Channels != 4) ||
		Stride < static_cast<int64>(Width) * Channels)
	{
		OutError = TEXT("Invalid body tracker or camera image layout.");
		return false;
	}
	const cv::Mat Frame(Height, Width, CV_MAKETYPE(CV_8U, Channels), const_cast<uint8*>(Data), Stride);
	const double Scale = static_cast<double>(DetectorSize) / FMath::Max(Width, Height);
	const cv::Size Size(FMath::Max(1, cvRound(Width * Scale)), FMath::Max(1, cvRound(Height * Scale)));
	const int32 PadX = (DetectorSize - Size.width) / 2;
	const int32 PadY = (DetectorSize - Size.height) / 2;
	cv::resize(Frame, Impl->Resized, Size);

	// The detector expects planar RGB with neutral padding after normalization to [-1, 1].
	TArray<float>& Input = Impl->Detector.Input;
	FMemory::Memzero(Input.GetData(), Input.Num() * sizeof(float));
	constexpr int32 Plane = DetectorSize * DetectorSize;
	for (int32 Y = 0; Y < Size.height; ++Y)
	{
		const uint8* Pixel = Impl->Resized.ptr<uint8>(Y);
		int32 Index = (Y + PadY) * DetectorSize + PadX;
		for (int32 X = 0; X < Size.width; ++X, ++Index, Pixel += Channels)
		{
			Input[Index] = Pixel[2] / 127.5f - 1.f;
			Input[Plane + Index] = Pixel[1] / 127.5f - 1.f;
			Input[2 * Plane + Index] = Pixel[0] / 127.5f - 1.f;
		}
	}
	if (!Impl->Detector.Run())
	{
		OutError = TEXT("DirectML person detector failed.");
		return false;
	}
	int32 Best = INDEX_NONE;
	float Highest = -MAX_flt;
	for (int32 I = 0; I < AnchorCount; ++I)
	{
		if (FMath::IsFinite(Impl->Logits[I]) && Impl->Logits[I] > Highest)
		{
			Best = I;
			Highest = Impl->Logits[I];
		}
	}
	if (Best == INDEX_NONE || Highest < 0.f)
	{
		return false;
	}
	const float* Box = Impl->Boxes + Best * 12;
	const cv::Point2f Center = Impl->Anchors[Best];
	const auto ImagePoint = [&](int32 Offset) {
		return cv::Point2d((Box[Offset] + Center.x - PadX) * (static_cast<double>(Width) / Size.width),
			(Box[Offset + 1] + Center.y - PadY) * (static_cast<double>(Height) / Size.height));
	};
	const cv::Point2d Hip = ImagePoint(4);
	const cv::Point2d Up = ImagePoint(6) - Hip;
	const double Radius = cv::norm(Up);
	if (!FMath::IsFinite(Radius) || Radius < 4.0)
	{
		return false;
	}
	const double AngleRad = FMath::Atan2(Up.x, -Up.y);
	cv::Mat Affine = cv::getRotationMatrix2D(cv::Point2f(Hip), FMath::RadiansToDegrees(AngleRad), 128.0 / Radius);
	Affine.at<double>(0, 2) += 128.0 - Hip.x;
	Affine.at<double>(1, 2) += 128.0 - Hip.y;
	cv::warpAffine(Frame, Impl->Crop, Affine, cv::Size(PoseSize, PoseSize));
	cv::cvtColor(Impl->Crop, Impl->CropRgb, Channels == 4 ? cv::COLOR_BGRA2RGB : cv::COLOR_BGR2RGB);
	cv::Mat PoseInput(PoseSize, PoseSize, CV_32FC3, Impl->Pose.Input.GetData());
	Impl->CropRgb.convertTo(PoseInput, CV_32F, 1.0 / 255.0);
	if (!Impl->Pose.Run())
	{
		OutError = TEXT("DirectML body landmark inference failed.");
		return false;
	}
	if (!FMath::IsFinite(Impl->Presence[0]) || Impl->Presence[0] < 0.5f)
	{
		return false;
	}
	const double Cos = FMath::Cos(AngleRad);
	const double Sin = FMath::Sin(AngleRad);
	cv::Matx23d CropToImage;
	if (OutImagePoints) cv::invertAffineTransform(Affine, CropToImage);
	for (int32 I = 0; I < LandmarkCount; ++I)
	{
		const float* Point = Impl->World + 3 * I;
		const float* Landmark = Impl->Landmarks + 5 * I;
		const float Logit = Landmark[3];
		cv::Vec2d Pixel(0., 0.);
		if (OutImagePoints) Pixel = CropToImage * cv::Vec3d(Landmark[0], Landmark[1], 1.);
		if (!FMath::IsFinite(Point[0]) || !FMath::IsFinite(Point[1]) || !FMath::IsFinite(Point[2]) ||
			!FMath::IsFinite(Logit) || !FMath::IsFinite(Pixel[0]) || !FMath::IsFinite(Pixel[1]))
		{
			OutPointsMeters.Reset();
			OutVisibility.Reset();
			if (OutImagePoints) OutImagePoints->Reset();
			return false;
		}
		OutPointsMeters.Emplace(Cos * Point[0] - Sin * Point[1], Sin * Point[0] + Cos * Point[1], Point[2]);
		OutVisibility.Add(1.f / (1.f + FMath::Exp(-FMath::Clamp(Logit, -50.f, 50.f))));
		if (OutImagePoints) OutImagePoints->Emplace(Pixel[0], Pixel[1]);
	}
	const FVector HipCenter = (OutPointsMeters[23] + OutPointsMeters[24]) * 0.5;
	for (FVector& Point : OutPointsMeters)
	{
		Point -= HipCenter;
	}
	return true;
#else
	OutError = TEXT("OpenCV is unavailable on this platform.");
	return false;
#endif
}
