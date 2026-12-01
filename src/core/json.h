#pragma once
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace core {

// A value read from JSON: the settings file, and what GitHub says about a release.
struct Json {
    enum class Kind { Null, Bool, Number, String, Array, Object };
    Kind kind = Kind::Null;
    std::wstring text;                  // a string's value; a number or true/false as written
    std::vector<std::pair<std::wstring, Json>> members;     // of an object
    std::vector<Json> items;                                // of an array

    // The whole of `source` as one value; nothing if it is not valid JSON.
    static std::optional<Json> Parse(const std::wstring& source);

    // An object's member of this name, or null.
    const Json* Find(const wchar_t* name) const;
    // The text of the member of this name; empty if there is none.
    std::wstring Text(const wchar_t* name) const;
};

// `text` as it is written between quotes.
std::wstring JsonEscape(const std::wstring& text);

}  // namespace core
