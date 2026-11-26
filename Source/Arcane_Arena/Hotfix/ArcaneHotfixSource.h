#pragma once
 
#include "CoreMinimal.h"

/**
 * 内容来源接口。
 * 领域层只通过它读取 manifest 和文件，不关心来源是本地目录还是 HTTP staging。
 */
class IArcaneHotfixSource
{
public:
	virtual ~IArcaneHotfixSource() = default;
	
	virtual bool LoadManifestText(FString& OutText, FString& OutError) = 0;
	virtual bool LoadFile(const FString& RelativePath, TArray<uint8>& OutData, FString& OutError) = 0;
};

class FArcaneLocalHotfixSource final : public IArcaneHotfixSource
{
public:
	explicit FArcaneLocalHotfixSource(FString InRoot)
		: Root(MoveTemp(InRoot))
	{
	}
	
	virtual bool LoadManifestText(FString& OutText, FString& OutError) override;
	virtual bool LoadFile(const FString& RelativePath, TArray<uint8>& OutData, FString& OutError) override;
	
private:
	FString Resolve(const FString& RelativePath) const;
	
	FString Root;
};

