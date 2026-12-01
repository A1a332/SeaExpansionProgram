#pragma once

#include "CoreMinimal.h"

/**
 * 按游戏语言选文案的小工具（中文 / 英文）。
 *
 * 为什么不走 UE 的 .locres 本地化：
 * mod 要多打包一套本地化资产（还得按语言目录命名 + 进 cook），配置和打包都容易出错；
 * 我们的文案总量很小（分类名 / 资源名 / 纯度 / 地图名），直接按 culture 选字符串最省事。
 * 语言在游戏启动时确定（游戏内换语言本来也要重启），所以结果可以安全缓存。
 *
 * 单独放一个几乎零依赖的文件，是为了让 `SEPGameInstanceModule`（地图/出生点文案）
 * 也能用，而不必把整个 SEPNodeBuildData 的头文件链拉进去。
 */
bool SEPSepIsChinese();

/** 当前语言是中文则返回 Zh，否则返回 En。 */
FText SEPSepLocalize(const TCHAR* Zh, const TCHAR* En);
