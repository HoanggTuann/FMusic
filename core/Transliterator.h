#pragma once
#include <string>
#include <vector>

namespace Transliterator {

// Trả về true nếu chuỗi UTF-8 chứa ký tự chữ viết không phải Latinh (CJK, Kana, Hangul, Kirin, Hy Lạp, Thái, Ả Rập...).
// Tiếng Việt và các ngôn ngữ chữ Quốc ngữ/chữ Latinh có dấu vẫn trả về false.
bool hasNonLatinScript(const std::string& utf8);

// Trả về true nếu chuỗi chứa Hiragana hoặc Katakana (nhận diện bài hát tiếng Nhật).
bool hasJapaneseKana(const std::string& utf8);

// Phiên âm 1 dòng UTF-8 sang chữ Latinh (Romaji / Pinyin / Revised Romanization / Latin).
// Trả về chuỗi rỗng nếu dòng chỉ gồm chữ Latinh.
std::string transliterateLine(const std::string& utf8, bool preferJapanese = false);

// Phiên âm hàng loạt các dòng lời bài hát (tự động nhận diện ngữ cảnh toàn bài).
std::vector<std::string> transliterateLines(const std::vector<std::string>& lines);

} // namespace Transliterator
