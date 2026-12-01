// Copyright Epic Games, Inc. All Rights Reserved.

using UnrealBuildTool;

public class MoCapSandbox : ModuleRules
{
    public MoCapSandbox(ReadOnlyTargetRules target) : base(target)
    {
        PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
        PublicDependencyModuleNames.AddRange(new[] { "Core", "CoreUObject", "Engine", "InputCore" });
        PrivateDependencyModuleNames.AddRange(new[] { "Sockets", "LiveLinkInterface", "NNE", "OpenCV", "OpenCVHelper" });
        PublicIncludePaths.Add("MoCapSandbox");

        if (target.bBuildEditor)
        {
            PrivateDependencyModuleNames.Add("LiveLink");
        }
        if (target.Platform == UnrealTargetPlatform.Win64 && !target.bBuildEditor)
        {
            foreach (string file in new[] {
                "person_detection_mediapipe_2023mar.onnx", "pose_estimation_mediapipe_2023mar.onnx",
                "LICENSE.person_detection_mediapipe", "LICENSE.pose_estimation_mediapipe", "README.md"
            })
            {
                RuntimeDependencies.Add("$(ProjectDir)/Model/" + file, StagedFileType.NonUFS);
            }
        }
    }
}
