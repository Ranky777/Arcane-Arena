#include "ArcaneHotfixSource.h"

bool FArcaneLocalHotfixSource::LoadManifestText(FString& OutText, FString& OutError)
{
	const FString Path = FPaths::Combine(Root, TEXT("manifest.json"));
	
	if (!FFileHelper::LoadFileToString(OutText, *Path))
	{
		OutError = FString::Printf(TEXT("读取 manifest 失败: %s"), *Path);
		
		return false;
	}
	
	return true;
}

bool FArcaneLocalHotfixSource::LoadFile(const FString& RelativePath, TArray<uint8>& OutData, FString& OutError)
{
	const FString FullPath = Resolve(RelativePath);
	
	if (FullPath.IsEmpty() || !FFileHelper::LoadFileToArray(OutData, *FullPath))
	{
		OutError = FString::Printf( TEXT("读取补丁文件失败: %s"), *RelativePath);
		
		return false;
	}
	
	return true;
}

FString FArcaneLocalHotfixSource::Resolve(const FString& RelativePath) const
{
	const FString FullRoot = FPaths::ConvertRelativePathToFull(Root);
	
	const FString FullPath = FPaths::ConvertRelativePathToFull(FPaths::Combine(FullRoot, RelativePath));
	
	// 防止 "../" 读到 Root 之外
	return FPaths::IsUnderDirectory(FullPath, FullRoot) ? FullPath : FString();
}
