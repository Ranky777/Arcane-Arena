#include "ArcaneHotfixTypes.h"

bool FArcaneHotfixManifest::ParseFromJson(const FString& JsonText, FString& OutError)
{
	// 中文 Windows 编辑器容易带 BOM，先剥掉
	FString CleanJson = JsonText;
	CleanJson.RemoveFromStart(TEXT("\xFEFF"));
	
	TSharedPtr<FJsonObject> Root;
	
	const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(CleanJson);
	
	if (!FJsonSerializer::Deserialize(Reader, Root))
	{
		OutError = TEXT("manifest.json 不是合法 JSON");
		return false;
	}
	
	if (!Root->TryGetStringField(TEXT("version"), Version) || Version.IsEmpty())
	{
		OutError = TEXT("manifest 缺少 version");
		return false;
	}
	
	Root->TryGetStringField(TEXT("minAppVersion"), MinAppVersion);
	
	const TArray<TSharedPtr<FJsonValue>>* EntriesJson = nullptr;
	if (!Root->TryGetArrayField(TEXT("entries"), EntriesJson) || !EntriesJson)
	{
		OutError = TEXT("manifest 缺少 entries");
		return false;
	}
	
	Entries.Reset();
	
	for (const TSharedPtr<FJsonValue>& Value : *EntriesJson)
	{
		const TSharedPtr<FJsonObject> Obj = Value.IsValid() ? Value->AsObject() : nullptr;
		
		if (!Obj.IsValid())
		{
			continue;
		}
		
		FArcaneHotfixEntry Entry;
		Entry.Path = Obj->GetStringField(TEXT("path"));
		Entry.Kind = Obj->GetStringField(TEXT("kind"));
		Obj->TryGetStringField(TEXT("sha1"), Entry.Sha1);
		
		if (Entry.Path.IsEmpty() || (Entry.Kind != TEXT("Lua") && Entry.Kind != TEXT("Pak")))
		{
			OutError = FString::Printf(
				TEXT("非法 entry: %s"), *Entry.Path);
			return false;
		}
		
		Entries.Add(MoveTemp(Entry));
	}
	
	return true;
}
