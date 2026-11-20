#pragma once

#include "window_view.hpp"

#include <th/core/result.hpp>
#include <th/interface/layout.hpp>
#include <th/lab/edit_session.hpp>

#include <string>
#include <string_view>
#include <vector>

// The edits of a control of a window, free of Qt: what each writes, as walks
// from the top list of its pack, and why one is refused. A window is edited
// in the copy the game reads; a place is written as the game reads it, the
// percent of the edge its alignment mode keeps, the pixel fields following.
namespace th::app {

/// The requests of one edit of a control: one step of the edit session of
/// the pack, applied as one batch named `label`. `note` is what the edit
/// leaves to be said: a key no string table carries, an axis the game
/// centres that a move leaves where it is.
struct WindowEdit
{
    std::string label;
    std::vector<lab::EditRequest> requests;
    std::string note;
};

/// The control `control` of the window (an index of window.controls) put at
/// `across` and `down` inside its parent, in design space pixels. Per axis by
/// its mode (ui::placeAlong): near the near percent, far the far percent,
/// both the two, each so the rule puts the edge on the pixel asked for at
/// 1920 x 1080 with the offsets as they are; centred the size alone; no mode
/// the pixel field. The pixel fields 23 to 26 follow the place, and a width
/// or height percent the control carries its size; a field it lacks is put in
/// where its class keeps it. A control of no size (a 3D model) moves its
/// middle. Refused: the copy of a window the game does not read, a size under
/// 1, a size given to a control whose record has none, a parent of no size
/// under a percent, and a place the control holds already.
[[nodiscard]] Result<WindowEdit> placeRequest(const OpenWindow& window, size_t control, ui::Span across, ui::Span down);

/// The picture field `field` of the control, and no other, set to the
/// picture `picture` names: a chunk or a name of a picture record of the
/// packs of the window. A field the game draws (ui::pictureStanding: 50 and
/// 51 of a panel, a button, a list, a memo, an edit; 50 of an image) gets
/// the chunk and the name, so a reference that named a picture alone gains
/// its chunk and the game draws it; any other field keeps its form, and one
/// holding the zero byte gets both. An empty `picture` takes the picture off:
/// the field goes back to the zero byte the game writes where a control has
/// none. The note says what the game makes of the field. Refused: a field
/// that names no picture in its class, a field the control does not carry,
/// a picture no pack holds, the picture the field names already in that
/// form, a picture taken off a field that holds none.
[[nodiscard]] Result<WindowEdit> pictureRequest(const OpenWindow& window, size_t control, u32 field,
                                                std::string_view picture);

/// The text of a label (54) or a button (167) set to `value`: a key of the
/// string tables, TAG@SCENE@ID, or a literal, written as it is. The note
/// says a key no table carries (`lookup` finds the line of a key) or that
/// the text is a literal. Refused: a control without a text, the value it
/// holds, an empty value.
[[nodiscard]] Result<WindowEdit> textRequest(const OpenWindow& window, size_t control, std::string_view value,
                                             const StringLookup& lookup);

/// One number field typed in the field list: a left, top, width or height
/// is a place (placeRequest() with that one value changed), any other field
/// the schema types as a number (an int, a float, a flag, a byte: 63 the
/// alignment of the text of a button) is set as it is, put in when the
/// control lacks it. Refused: a field the schema gives no number type, a value that
/// is no number of that type, the value it holds.
[[nodiscard]] Result<WindowEdit> fieldRequest(const OpenWindow& window, size_t control, u32 field,
                                              std::string_view value);

/// A picture of the interface a picture request takes: the picture records
/// of the packs of the window (the patch pack names those of the base pack),
/// one per chunk, in the order of the packs and of their records.
struct PictureChoice
{
    std::string pack; // the file of the pack, "Interface.prp"
    std::string chunk;
    std::string name;
};

[[nodiscard]] std::vector<PictureChoice> pictureChoices(const OpenWindow& window);

} // namespace th::app
