// UI strings of the save data dialogs, in Japanese or in English by the region, and the formatting of the texts built from save data. Source files
// are UTF-8, and the strings are plain data, so they live in this one header.

#pragma once

#include <cstdint>
#include <ctime>
#include <optional>
#include <string>
#include <string_view>

#include "core/region.h"

namespace tox2 {

constexpr std::string_view byRegion(std::string_view japanese, std::string_view english) {
    return kRegion.english ? english : japanese;
}

inline constexpr std::string_view kHeadingSave = byRegion("セーブ", "Save");
inline constexpr std::string_view kHeadingLoad = byRegion("ロード", "Load");
inline constexpr std::string_view kHeadingDelete = byRegion("削除", "Delete");  // reserved for Delete2
inline constexpr std::string_view kLegendEnter = byRegion("決定", "Confirm");
inline constexpr std::string_view kLegendBack = byRegion("戻る", "Back");
inline constexpr std::string_view kNewDataTitle = byRegion("新しいデータ", "New Data");
inline constexpr std::string_view kNewDataLine = byRegion("新しいデータを作成します", "Create new save data");
inline constexpr std::string_view kEmptyList = byRegion("セーブデータがありません", "There is no save data.");
inline constexpr std::string_view kConfirmSaveNew = byRegion("新しいデータにセーブしますか？", "Save as new data?");
// Deliberately not RPCS3's "save this data?" text, which it also shows for a load list's new-data row.
inline constexpr std::string_view kConfirmLoadNew = byRegion("新しいデータを作成しますか？", "Create new data?");
inline constexpr std::string_view kConfirmOverwrite = byRegion("このデータに上書きしますか？", "Overwrite this data?");
inline constexpr std::string_view kConfirmLoad = byRegion("このデータをロードしますか？", "Load this data?");
inline constexpr std::string_view kConfirmDelete = byRegion("このデータを削除しますか？", "Delete this data?");  // reserved for Delete2
inline constexpr std::string_view kErrorNoSpace = byRegion("空き容量が足りません。", "There is not enough free space.");
inline constexpr std::string_view kErrorNeedSpaceLabel = byRegion("必要な空き容量：", "Space needed: ");  // followed by "N KB"
inline constexpr std::string_view kErrorFailure = byRegion("セーブまたはロードに失敗しました。", "Saving or loading failed.");
inline constexpr std::string_view kErrorBroken = byRegion("セーブデータが壊れています。", "The save data is damaged.");
inline constexpr std::string_view kErrorNoData = byRegion("セーブデータが見つかりません。", "No save data was found.");
inline constexpr std::string_view kButtonYes = byRegion("はい", "Yes");
inline constexpr std::string_view kButtonNo = byRegion("いいえ", "No");
inline constexpr std::string_view kButtonOk = "OK";

// Decimal units as RPCS3: ceil(bytes / 1000) "N KB"; above 1000 KB, ceil(KB / 1000) "N MB".
std::string formatSaveSize(std::uint64_t bytes);
// Locale-independent "YYYY/MM/DD  HH:MM" (zero-padded, two spaces) of a broken-down local time.
std::string formatSaveDate(const std::tm& local);
// Row line 2: date, three spaces, size.
std::string saveRowInfo(const std::tm& local_mtime, std::uint64_t bytes);
// Confirmation text: `question`, blank line, then title, subtitle, date, size each on a line, blank line, detail.
// An empty field keeps its line.
std::string saveConfirmText(std::string_view question, std::string_view title, std::string_view subtitle,
                            std::string_view date, std::string_view size, std::string_view detail);
// The OK-dialog text for a CBRESULT error; nullopt for results without a dialog (PARAM error).
// ERR_INVALID returns `invalid_msg` as given (empty when the game's pointer is null).
std::optional<std::string> saveErrorText(std::int32_t cb_result, std::int32_t need_kb, std::string_view invalid_msg);

}  // namespace tox2
