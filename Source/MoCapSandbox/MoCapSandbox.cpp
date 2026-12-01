// Copyright Epic Games, Inc. All Rights Reserved.

#include "MoCapSandbox.h"
#include "Modules/ModuleManager.h"
#if WITH_EDITOR
#include "HAL/IConsoleManager.h"
#include "Misc/FileHelper.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#endif

IMPLEMENT_PRIMARY_GAME_MODULE( FDefaultGameModuleImpl, MoCapSandbox, "MoCapSandbox" );

DEFINE_LOG_CATEGORY(LogMoCapSandbox)

#if WITH_EDITOR
namespace
{
	FAutoConsoleCommand CheckAssets(TEXT("mocap.CheckAssets"), TEXT("Check studio assets in this editor session."),
		FConsoleCommandWithArgsDelegate::CreateLambda([](const TArray<FString>& Args)
		{
			FGuid Run;
			if (Args.Num() != 1 || !FGuid::ParseExact(Args[0], EGuidFormats::Digits, Run)) return;
			const bool bStudio = FPackageName::DoesPackageExist(TEXT("/Game/Studio/Lvl_Studio"));
			const bool bBody = FPackageName::DoesPackageExist(TEXT("/Game/Characters/Mannequins/Meshes/SKM_Manny_Simple"));
			const FString Result = FString::Printf(TEXT("%s\n%s"), bStudio ? TEXT("True") : TEXT("False"), bBody ? TEXT("True") : TEXT("False"));
			FFileHelper::SaveStringToFile(Result, *(FPaths::ProjectSavedDir() / TEXT("Tests/Quiet") / Args[0] / TEXT("assets.txt")));
		}));
}
#endif
