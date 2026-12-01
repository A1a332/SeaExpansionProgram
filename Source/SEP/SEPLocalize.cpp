#include "SEPLocalize.h"

#include "Internationalization/Internationalization.h"
#include "Internationalization/Culture.h"   // FCulture（GetName 需要完整类型）

DEFINE_LOG_CATEGORY_STATIC(LogSEPLocale, Log, All);

bool SEPSepIsChinese()
{
    // 语言在启动时固定（换语言要重启游戏），缓存一次即可。
    static const bool bChinese = []()
    {
        const TSharedPtr<const FCulture> Culture = FInternationalization::Get().GetCurrentCulture();
        const FString Name = Culture.IsValid() ? Culture->GetName() : FString(TEXT("en"));
        const bool bZh = Name.StartsWith(TEXT("zh"), ESearchCase::IgnoreCase);
        UE_LOG(LogSEPLocale, Warning,
            TEXT("[SEPLocale] culture='%s' -> using %s texts"),
            *Name, bZh ? TEXT("Chinese") : TEXT("English"));
        return bZh;
    }();
    return bChinese;
}

FText SEPSepLocalize(const TCHAR* Zh, const TCHAR* En)
{
    return FText::FromString(SEPSepIsChinese() ? FString(Zh) : FString(En));
}
