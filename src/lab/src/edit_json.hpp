#pragma once

#include <th/core/json.hpp>
#include <th/core/result.hpp>
#include <th/core/types.hpp>
#include <th/lab/edit_session.hpp>

#include <functional>
#include <string>
#include <string_view>

/// An edit of a session as an object of the recipe and back.
namespace th::lab::edit_json {

/// Two hex digits per byte, lower case.
[[nodiscard]] std::string hexOf(ByteSpan bytes);

/// The text of a member of an object; refused, naming `what`, when the
/// member is absent or no text.
[[nodiscard]] Result<std::string> stringMember(const json::Value& object, std::string_view key, std::string_view what);

/// A whole number from 0 to `high` in a member of an object.
[[nodiscard]] Result<u64> numberMember(const json::Value& object, std::string_view key, std::string_view what,
                                       u64 high);

/// The object of one request, as the recipe keeps it: the key and the string
/// of a text, the template and the place of an add, the source and the target
/// of a copy, the record of a removal, the place, the field and the value of
/// a field set; a batch with its parts.
[[nodiscard]] json::Value editJson(const SessionEdit& edit);

/// The path a recipe gives the picture file of a texture edit.
using PictureNamer = std::function<std::string(const TexturePicture&)>;

/// The same, the picture files of texture edits named by `names`.
[[nodiscard]] json::Value editJson(const SessionEdit& edit, const PictureNamer& names);

/// The request of one object of the recipe; `what` names it in a refusal
/// ("edit 3 of the recipe").
[[nodiscard]] Result<EditRequest> requestOf(const json::Value& object, const std::string& what);

} // namespace th::lab::edit_json
