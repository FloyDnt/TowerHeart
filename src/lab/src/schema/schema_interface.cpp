#include "tables.hpp"

// The window layouts of the interface packs: a record of item 39 per window,
// a tree of control records under it. Every control shares the fields of the
// engine's base control (name, place, alignment); the type adds its pictures,
// its font and its text. Positions are integers of a 1920 x 1080 design space.
// A shared field is listed under a class only when a control of that class
// carries it somewhere in the game: a gauge has no width percentage, a 3D
// model no size at all.

namespace th::lab::tables {
namespace {

constexpr FieldEntry kLayout[] = {
    {"1", "payload", FieldType::List, "The one block of the record: {30 -> the root controls}.", Confidence::Fact,
     true},
    {"1/30", "controls", FieldType::Records, "The root controls of the window, {1 -> records}; one to four of them.",
     Confidence::Fact, true},
    {"19", "endMarker", FieldType::Int32, "Always -1.", Confidence::Fact, true},
    {"20", "chunk", FieldType::String, "Chunk of the record, [16281]0\\1 in the base pack, [29081]0\\N in the patch.",
     Confidence::Fact, true},
    {"21", "name", FieldType::String, "Name of the window: AnnounceWin, Options, Forge.", Confidence::Fact, true},
    {"22", "globalId", FieldType::Id, "The global id every namespace record carries, (pack id << 22) | index.",
     Confidence::Fact, true},
    {"23", "flag", FieldType::Bool8, "One byte, 1 on all 160 records.", Confidence::Fact, true},
};

// The fields every control shares, whatever its type. The names of the
// alignment fields follow the property table of the engine (AlignWidth,
// AlTopOffset, AlLeftPct and so on); which id is which was read off the
// controls themselves: 146 equals top / parent height on 1 249 controls of
// 1 733, 148 left / parent width on 1 314 of 1 749, 150 width / parent width
// on 1 200 of 1 352, 151 height / parent height on 1 069 of 1 114.
constexpr FieldEntry fChildren{"20",
                               "children",
                               FieldType::Records,
                               "The controls inside this one, {1 -> records}; a leaf holds the empty form 01 01 00 00.",
                               Confidence::Fact,
                               true};
constexpr FieldEntry fName{
    "22", "name", FieldType::String, "Name of the control, unique inside most windows.", Confidence::Fact, true};
constexpr FieldEntry fLeft{"23", "left", FieldType::Int32,
                           "Left edge inside the parent, design space pixels; the field is left out for zero.",
                           Confidence::Fact};
constexpr FieldEntry fTop{"24", "top", FieldType::Int32,
                          "Top edge inside the parent, design space pixels; left out for zero.", Confidence::Fact};
constexpr FieldEntry fWidth{"25", "width", FieldType::Int32, "Width in design space pixels.", Confidence::Fact};
constexpr FieldEntry fHeight{"26", "height", FieldType::Int32, "Height in design space pixels.", Confidence::Fact};
constexpr FieldEntry fVisible{"27", "visible", FieldType::Bool8,
                              "1 on nine controls in ten; the ones without it are the ones the game shows on an event.",
                              Confidence::Hypothesis};
constexpr FieldEntry fDepthOrder{"28", "depthOrder", FieldType::Int32,
                                 "100 on labels and buttons, 10 to 10000 elsewhere; Depth Order or TabOrder of the "
                                 "property table.",
                                 Confidence::Hypothesis};
constexpr FieldEntry fTransparent{"31", "transparent", FieldType::Bool8,
                                  "1 on two panels in three and on nearly every tab control, on one label in sixty.",
                                  Confidence::Hypothesis};
constexpr FieldEntry fSerial{"33",
                             "serial",
                             FieldType::Int32,
                             "A running number of the editor, unique inside 139 windows of 160.",
                             Confidence::Hypothesis,
                             true};
constexpr FieldEntry fOwner{"40",
                            "owner",
                            FieldType::Int32,
                            "-1 on every control of the game; Owner of the property table.",
                            Confidence::Hypothesis,
                            true};
constexpr FieldEntry fAlignWidth{"140", "alignWidth", FieldType::Int32,
                                 "How the control follows the width of its parent: 1 the left edge by 148 and 144, 2 "
                                 "the right edge by 149 and 145, 3 both, 4 centred at the width 25; shown by a frame "
                                 "of the game at 1920 x 1080 (modes 2, 3 and 4 of Options).",
                                 Confidence::Fact};
constexpr FieldEntry fAlignHeight{"141", "alignHeight", FieldType::Int32,
                                  "The same for the height: 1 the top by 146 and 142, 2 the bottom by 147 and 143, 3 "
                                  "both, 4 centred; modes 1 and 2 shown by a frame of the game.",
                                  Confidence::Fact};
constexpr FieldEntry fTopOffset{"142", "topOffset", FieldType::Int32,
                                "Pixels added to the top topPercent gives (modes 1 and 3): the buttons of Options "
                                "stand 10 below 40, 46 and 52 %.",
                                Confidence::Fact};
constexpr FieldEntry fBottomOffset{"143", "bottomOffset", FieldType::Int32,
                                   "Pixels added to the bottom gap bottomPercent gives (modes 2 and 3).",
                                   Confidence::Hypothesis};
constexpr FieldEntry fLeftOffset{"144", "leftOffset", FieldType::Int32,
                                 "Pixels added to the left leftPercent gives (modes 1 and 3).", Confidence::Hypothesis};
constexpr FieldEntry fRightOffset{"145", "rightOffset", FieldType::Int32,
                                  "Pixels added to the right gap rightPercent gives (modes 2 and 3).",
                                  Confidence::Hypothesis};
constexpr FieldEntry fTopPercent{"146", "topPercent", FieldType::Float32,
                                 "Top as a percentage of the parent height, where the game puts it under modes 1 and 3 "
                                 "whatever the pixel field says.",
                                 Confidence::Fact};
constexpr FieldEntry fBottomPercent{"147", "bottomPercent", FieldType::Float32,
                                    "Bottom gap as a percentage of the parent height, under modes 2 and 3.",
                                    Confidence::Fact};
constexpr FieldEntry fLeftPercent{"148", "leftPercent", FieldType::Float32,
                                  "Left as a percentage of the parent width, under modes 1 and 3.", Confidence::Fact};
constexpr FieldEntry fRightPercent{"149", "rightPercent", FieldType::Float32,
                                   "Right gap as a percentage of the parent width, under modes 2 and 3: the game put "
                                   "the column of Options 7 % from the right, not at its pixel field.",
                                   Confidence::Fact};
constexpr FieldEntry fWidthPercent{"150", "widthPercent", FieldType::Float32,
                                   "Width as a percentage of the parent width: equal on 1 200 controls of 1 352; the "
                                   "game sizes a control by the width 25 where this field is absent.",
                                   Confidence::Fact};
constexpr FieldEntry fHeightPercent{"151", "heightPercent", FieldType::Float32,
                                    "Height as a percentage of the parent height: equal on 1 069 controls of 1 114.",
                                    Confidence::Fact};
constexpr FieldEntry fHint{"152", "hint", FieldType::String,
                           "Scanner on two panels, 0 on a label; Hint of the property table.", Confidence::Hypothesis};
constexpr FieldEntry fTabOrder{"153", "tabOrder", FieldType::Int32,
                               "1 to 24 through the buttons and tabs of a window (CheatBtn1 to 15 carry 10 to 24), -1 "
                               "out of the order; the game showed buttons of 2, 3 and 4 and hid two of 7 and 8.",
                               Confidence::Hypothesis};
constexpr FieldEntry fPlatforms{"154", "platforms", FieldType::Int32,
                                "1 the console alone (the gamepad hints, the save device), 2 the PC alone (display "
                                "mode, refresh rate); absent on both. PlatformsShow of the property table.",
                                Confidence::Hypothesis};

// The text style block of the controls that draw text: four colours, red in
// the low byte like the colours of the effects (the highlight of the buttons
// comes out orange that way), an alignment pair and the text height.
#define TH_UI_STYLE_COLOURS(field)                                                                                     \
    {field, "style", FieldType::List, "Text style: colours, alignment and height.", Confidence::Fact, true},           \
        {field "/20", "color", FieldType::Color, "Text colour, white on most controls.", Confidence::Hypothesis},      \
        {field "/21", "colorHighlighted", FieldType::Color, "Text colour of the highlighted state.",                   \
         Confidence::Hypothesis},                                                                                      \
        {field "/22", "colorSelected", FieldType::Color, "Text colour of the selected state.",                         \
         Confidence::Hypothesis},                                                                                      \
        {field "/23", "colorDisabled", FieldType::Color, "Text colour of the disabled state.",                         \
         Confidence::Hypothesis},                                                                                      \
    {                                                                                                                  \
        field "/31", "textHeight", FieldType::Int32, "21 to 80, the height of the glyphs in design space pixels.",     \
            Confidence::Hypothesis                                                                                     \
    }
#define TH_UI_STYLE_FIELDS(field)                                                                                      \
    TH_UI_STYLE_COLOURS(field),                                                                                        \
        {field "/28", "alignHorizontal", FieldType::Int32, "1 to 3; TextAlignment of the property table.",             \
         Confidence::Hypothesis},                                                                                      \
    {                                                                                                                  \
        field "/29", "alignVertical", FieldType::Int32, "1 to 3, equal to the horizontal value on every control.",     \
            Confidence::Hypothesis                                                                                     \
    }

constexpr FieldEntry kPanel[] = {
    fChildren,
    fName,
    fLeft,
    fTop,
    fWidth,
    fHeight,
    fVisible,
    fDepthOrder,
    fTransparent,
    fSerial,
    fOwner,
    {"50", "frame", FieldType::Ref,
     "The frame the game draws, the first of eight pieces, where the block carries the chunk (20) beside the name "
     "(21); a name alone draws nothing (gate 10: Column, DisplayPnl, OptionsPnl).",
     Confidence::Fact},
    {"51", "background", FieldType::Ref,
     "The ground the game draws inside the frame, where the block carries the chunk; a name alone draws nothing "
     "(gate 10).",
     Confidence::Fact},
    {"54", "undrawnFrame", FieldType::Ref,
     "{20 chunk, 21 name} of a frame the game does not draw: it draws 50 (gate 10: DisplayPnl names another here).",
     Confidence::Hypothesis},
    {"55", "undrawnBackground", FieldType::Ref,
     "{20 chunk, 21 name} of a ground the game does not draw: it draws 51 (gates 8 and 10: Column, DisplayPnl).",
     Confidence::Hypothesis},
    fAlignWidth,
    fAlignHeight,
    fTopOffset,
    fBottomOffset,
    fLeftOffset,
    fRightOffset,
    fTopPercent,
    fBottomPercent,
    fLeftPercent,
    fRightPercent,
    fWidthPercent,
    fHeightPercent,
    fHint,
};

constexpr FieldEntry kLabel[] = {
    fChildren,
    fName,
    fLeft,
    fTop,
    fWidth,
    fHeight,
    fVisible,
    fDepthOrder,
    fTransparent,
    fSerial,
    fOwner,
    {"50", "font", FieldType::Ref,
     "{20 name, 21 name} of the font: Overlord, Subtitle or Title, the TrueType files; a zero byte on two labels.",
     Confidence::Fact},
    TH_UI_STYLE_FIELDS("52"),
    {"53", "textAlignment", FieldType::Byte,
     "Where the text stands across the label: absent left, 1 centred (696 labels), 2 right (276); gate 10: the titles "
     "centred, Brightness and Subtitles right.",
     Confidence::Fact},
    {"54", "text", FieldType::Ref,
     "{20 text}: a key of the string tables (SYSTEM_RPK@WORLDSTONE_WNDOW@TITLE) on 704 labels, a literal on 67.",
     Confidence::Fact},
    fAlignWidth,
    fAlignHeight,
    fTopOffset,
    fBottomOffset,
    fLeftOffset,
    fRightOffset,
    fTopPercent,
    fBottomPercent,
    fLeftPercent,
    fRightPercent,
    fWidthPercent,
    fHeightPercent,
    fHint,
    fPlatforms,
};

constexpr FieldEntry kButton[] = {
    fChildren,
    fName,
    fLeft,
    fTop,
    fWidth,
    fHeight,
    fVisible,
    fDepthOrder,
    fTransparent,
    fSerial,
    fOwner,
    {"50", "frame", FieldType::Ref,
     "The frame of the normal state, drawn where the block carries the chunk beside the name as a panel draws its "
     "50; a name alone draws nothing (gate 11: Audio of Options given its chunks stands in the frame).",
     Confidence::Fact},
    {"51", "background", FieldType::Ref,
     "The ground of the normal state inside the frame, drawn where the block carries the chunk; a name alone draws "
     "nothing (gate 11).",
     Confidence::Fact},
    {"54", "undrawnFrame", FieldType::Ref,
     "{20 chunk, 21 name} of a frame the game does not draw (DisplayBtn of Options carries one, drawn as its text).",
     Confidence::Hypothesis},
    {"55", "undrawnBackground", FieldType::Ref,
     "{20 chunk, 21 name} of a ground the game does not draw (AcceptBtn of the display options carries one).",
     Confidence::Hypothesis},
    {"60", "font", FieldType::Ref, "{20 name, 21 name} of the font of the caption.", Confidence::Fact, true},
    TH_UI_STYLE_FIELDS("62"),
    {"63", "textAlignment", FieldType::Byte,
     "Where the caption stands across the button: absent left (78 buttons), 1 centred (600), 2 right (65); gate 10: "
     "Accept left, Back 8 pixels inside the right edge, the buttons of Options centred.",
     Confidence::Fact},
    {"64", "highlightName", FieldType::Ref,
     "The frame of the highlighted state, the first of eight pieces (MainInt_ButStretch2.TIF[9] on 677 buttons); not "
     "the picture 65 names. Not drawn: the highlighted Display of Options, its 64 with the chunk, stood bare (gate "
     "11); the highlight of a button is the colour of its text.",
     Confidence::Hypothesis},
    {"65", "highlight", FieldType::Ref,
     "The background of the highlighted state (MainInt_ButStretch2.TIF[17] on 501 buttons, the middle piece of the "
     "frame 64 opens); not drawn, as 64 (gate 11).",
     Confidence::Hypothesis},
    {"77", "selectedName", FieldType::Ref,
     "The frame of the selected state, the first of eight pieces (MainInt_ButStretch2.TIF[18] on 184 buttons); not "
     "the picture 78 names.",
     Confidence::Hypothesis},
    {"78", "selected", FieldType::Ref, "The background of the selected state.", Confidence::Hypothesis},
    fAlignWidth,
    fAlignHeight,
    fTopOffset,
    fBottomOffset,
    fLeftOffset,
    fRightOffset,
    fTopPercent,
    fBottomPercent,
    fLeftPercent,
    fRightPercent,
    fWidthPercent,
    fHeightPercent,
    fTabOrder,
    fPlatforms,
    {"167", "text", FieldType::Ref,
     "{20 text}: the caption, a key of the string tables (SYSTEM_RPK@GENERIC_MENU@BACK) on 527 buttons, a literal "
     "on 20.",
     Confidence::Fact},
};

constexpr FieldEntry kListBox[] = {
    fChildren,
    fName,
    fLeft,
    fTop,
    fWidth,
    fHeight,
    fVisible,
    fDepthOrder,
    fTransparent,
    fSerial,
    fOwner,
    {"51", "background", FieldType::Ref,
     "The ground, taken to be drawn as that of a panel: where the block carries the chunk beside the name.",
     Confidence::Hypothesis},
    {"55", "undrawnBackground", FieldType::Ref,
     "{20 chunk, 21 name} of a ground taken not to be drawn, as 55 of a panel.", Confidence::Hypothesis},
    {"60", "font", FieldType::Ref, "{20 name, 21 name} of the font of the rows.", Confidence::Fact, true},
    TH_UI_STYLE_FIELDS("62"),
    {"66", "itemSpacing", FieldType::Int32, "6 or 20; ItemSpacing of the property table.", Confidence::Hypothesis},
    {"67", "rowBackground", FieldType::Ref, "The picture behind a row; ILLineBack of the property table.",
     Confidence::Hypothesis},
    {"68", "scrollBar", FieldType::Records, "The scroll bar of the list, one VScrollBar control, {1 -> records}.",
     Confidence::Fact, true},
    fAlignWidth,
    fAlignHeight,
    fTopOffset,
    fBottomOffset,
    fTopPercent,
    fBottomPercent,
    fLeftPercent,
    fRightPercent,
    fWidthPercent,
    fHeightPercent,
    fTabOrder,
};

constexpr FieldEntry kVScrollBar[] = {
    fChildren,
    fName,
    fLeft,
    fTop,
    fWidth,
    fHeight,
    fDepthOrder,
    fSerial,
    fOwner,
    {"50", "lineBack", FieldType::Ref, "{20 chunk, 21 name} of a picture; the bar is drawn from five of them.",
     Confidence::Fact, true},
    {"53", "lineBackHighlighted", FieldType::Ref, "Picture of the bar when highlighted.", Confidence::Hypothesis},
    {"55", "lineTab", FieldType::Ref, "Picture of the tab that slides.", Confidence::Hypothesis},
    {"56", "lineTabHighlighted", FieldType::Ref, "Picture of the tab when highlighted.", Confidence::Hypothesis},
    {"61", "scrollBackground", FieldType::Ref, "Picture behind the bar.", Confidence::Hypothesis},
    fAlignWidth,
    fAlignHeight,
    fTopOffset,
    fBottomOffset,
    fLeftOffset,
    fRightOffset,
    fTopPercent,
    fBottomPercent,
    fRightPercent,
    fHeightPercent,
    fTabOrder,
};

constexpr FieldEntry kHScrollBar[] = {
    fChildren,
    fName,
    fLeft,
    fTop,
    fWidth,
    fHeight,
    fVisible,
    fDepthOrder,
    fTransparent,
    fSerial,
    fOwner,
    {"50", "lineBack", FieldType::Ref, "{20 chunk, 21 name} of a picture; the bar is drawn from five of them.",
     Confidence::Fact, true},
    {"53", "lineBackHighlighted", FieldType::Ref, "Picture of the bar when highlighted.", Confidence::Hypothesis},
    {"55", "lineTab", FieldType::Ref, "Picture of the tab that slides.", Confidence::Hypothesis},
    {"56", "lineTabHighlighted", FieldType::Ref, "Picture of the tab when highlighted.", Confidence::Hypothesis},
    {"59", "max", FieldType::Int32, "100 on 20 sliders, 200 on 2; Max of the property table.", Confidence::Hypothesis,
     true},
    {"61", "scrollBackground", FieldType::Ref, "Picture behind the bar.", Confidence::Hypothesis},
    fAlignWidth,
    fAlignHeight,
    fTopOffset,
    fLeftOffset,
    fTopPercent,
    fLeftPercent,
    fRightPercent,
    fTabOrder,
};

constexpr FieldEntry kEdit[] = {
    fChildren,
    fName,
    fLeft,
    fTop,
    fWidth,
    fHeight,
    fVisible,
    fTransparent,
    fSerial,
    fOwner,
    {"51", "background", FieldType::Ref,
     "The ground, taken to be drawn as that of a panel: where the block carries the chunk beside the name.",
     Confidence::Hypothesis},
    {"55", "undrawnBackground", FieldType::Ref,
     "{20 chunk, 21 name} of a ground taken not to be drawn, as 55 of a panel.", Confidence::Hypothesis},
    {"60", "font", FieldType::Ref, "{20 name, 21 name} of the font.", Confidence::Fact, true},
    {"61", "placeholder", FieldType::String, "A sample text of the editor (Hello There!!!) on half of the inputs.",
     Confidence::Hypothesis},
    TH_UI_STYLE_COLOURS("62"),
    {"64", "textBorderWidth", FieldType::Int32, "5 or 10.", Confidence::Hypothesis},
    {"65", "textBorderHeight", FieldType::Int32, "-3 to 4.", Confidence::Hypothesis},
    {"67", "cursorString", FieldType::String, "The caret, | on every input that carries it.", Confidence::Hypothesis},
    fAlignWidth,
    fAlignHeight,
    fTopPercent,
    fLeftPercent,
    fWidthPercent,
    fHeightPercent,
    fTabOrder,
};

constexpr FieldEntry kGauge[] = {
    fChildren,
    fName,
    fLeft,
    fTop,
    fWidth,
    fHeight,
    fVisible,
    fDepthOrder,
    fTransparent,
    fSerial,
    fOwner,
    {"62", "max", FieldType::Int32, "100 on every gauge.", Confidence::Hypothesis, true},
    {"63", "value", FieldType::Int32, "100 on 26 gauges, 50 on 2.", Confidence::Hypothesis, true},
    {"65", "back", FieldType::Ref, "{20 chunk, 21 name} of the first picture of the gauge, or a zero byte on two.",
     Confidence::Fact},
    {"66", "fill", FieldType::Ref, "{20 chunk, 21 name} of the second picture.", Confidence::Fact},
    {"67", "front", FieldType::Ref, "{20 chunk, 21 name} of the third picture.", Confidence::Fact},
    fAlignWidth,
    fAlignHeight,
    fTopOffset,
    fLeftOffset,
    fTopPercent,
    fBottomPercent,
    fRightPercent,
};

constexpr FieldEntry kMemo[] = {
    fChildren,
    fName,
    fLeft,
    fTop,
    fWidth,
    fHeight,
    fVisible,
    fDepthOrder,
    fTransparent,
    fSerial,
    fOwner,
    {"51", "background", FieldType::Ref,
     "The ground, taken to be drawn as that of a panel: where the block carries the chunk beside the name.",
     Confidence::Hypothesis},
    {"55", "undrawnBackground", FieldType::Ref,
     "{20 chunk, 21 name} of a ground taken not to be drawn, as 55 of a panel.", Confidence::Hypothesis},
    {"60", "font", FieldType::Ref, "{20 name, 21 name} of the font.", Confidence::Fact, true},
    TH_UI_STYLE_FIELDS("62"),
    {"65", "textBorderWidth", FieldType::Int32, "4, 5 or 20.", Confidence::Hypothesis},
    {"66", "textBorderHeight", FieldType::Int32, "2, 4 or 5.", Confidence::Hypothesis},
    {"67", "rowBackground", FieldType::Ref, "A picture behind the lines.", Confidence::Hypothesis},
    {"68", "scrollBar", FieldType::Records, "The scroll bar of the memo, a VScrollBar control, {1 -> records}.",
     Confidence::Fact, true},
    fAlignWidth,
    fAlignHeight,
    fTopOffset,
    fBottomOffset,
    fLeftOffset,
    fRightOffset,
    fTopPercent,
    fBottomPercent,
    fLeftPercent,
    fRightPercent,
    fWidthPercent,
    fHeightPercent,
    fTabOrder,
};

constexpr FieldEntry kImage[] = {
    fChildren,
    fName,
    fLeft,
    fTop,
    fWidth,
    fHeight,
    fVisible,
    fDepthOrder,
    fTransparent,
    fSerial,
    fOwner,
    {"50", "picture", FieldType::Ref, "{20 chunk, 21 name} of the picture drawn.", Confidence::Fact, true},
    {"51", "tint", FieldType::Int32, "16782337 on 315 pictures, absent on 17.", Confidence::Hypothesis},
    fAlignWidth,
    fAlignHeight,
    fTopOffset,
    fBottomOffset,
    fRightOffset,
    fTopPercent,
    fBottomPercent,
    fLeftPercent,
    fRightPercent,
};

constexpr FieldEntry kEffect[] = {
    fChildren,
    fName,
    fWidth,
    fHeight,
    fVisible,
    fSerial,
    fOwner,
    {"83", "effect", FieldType::Ref, "{20 chunk, 21 name} of an effect record, or a zero byte.", Confidence::Fact,
     true},
    fAlignWidth,
    fAlignHeight,
};

constexpr FieldEntry kModel[] = {
    fChildren,
    fName,
    fVisible,
    fDepthOrder,
    fSerial,
    fOwner,
    {"50", "animation", FieldType::Ref,
     "{20 chunk, 21 name} of an animation record of another pack ([MINION]ANIM\\12).", Confidence::Fact, true},
    {"51", "model", FieldType::Ref, "{20 chunk, 21 name} of a model record of another pack ([MINION]OBJ\\59).",
     Confidence::Fact, true},
    {"52", "scaleWithViewport", FieldType::Int32, "0 or 1; Scale with Viewport of the property table.",
     Confidence::Hypothesis, true},
    {"54", "scale", FieldType::Float32, "0.055 to 0.21; Scale of the property table.", Confidence::Hypothesis, true},
    {"55", "angles", FieldType::Vec3, "Angle X, Y, Z in radians: pi, pi / 2 and -110 degrees occur.", Confidence::Fact},
    {"56", "lightingSet", FieldType::Byte, "1 or 2 on 17 models; Lighting Set Index of the property table.",
     Confidence::Hypothesis},
    fAlignWidth,
    fAlignHeight,
    fTopOffset,
    fBottomOffset,
    fLeftOffset,
    fRightOffset,
    fTopPercent,
    fBottomPercent,
    fRightPercent,
};

constexpr FieldEntry kTabControl[] = {
    fChildren,
    fName,
    fLeft,
    fTop,
    fWidth,
    fHeight,
    fVisible,
    fDepthOrder,
    fTransparent,
    fSerial,
    fOwner,
    {"51", "tab", FieldType::Ref, "{20 chunk, 21 name} of the picture of a tab.", Confidence::Fact, true},
    {"52", "tabSelected", FieldType::Ref, "{20 chunk, 21 name} of the picture of the selected tab.",
     Confidence::Hypothesis, true},
    {"54", "font", FieldType::Ref, "{20 name, 21 name} of the font of the tab captions.", Confidence::Fact, true},
    TH_UI_STYLE_FIELDS("56"),
    {"60", "tabHighlighted", FieldType::Ref, "A picture, the highlighted tab.", Confidence::Hypothesis},
    {"61", "pages", FieldType::Records, "The controls of the pages, {1 -> records}; empty on 34 tab controls.",
     Confidence::Fact, true},
    fAlignWidth,
    fAlignHeight,
    fTopOffset,
    fLeftOffset,
    fRightOffset,
    fTopPercent,
    fLeftPercent,
    fRightPercent,
    fWidthPercent,
    fTabOrder,
    fPlatforms,
};

constexpr ClassSchema kClasses[] = {
    {"interfaceLayout", ClassFlag(35, 0, 113, 0), true, Scope::Pack,
     "One window of the interface: a tree of controls in a 1920 x 1080 design space.", kLayout},
    {"uiPanel", ClassFlag(4, 0, 113, 0), true, Scope::Pack, "A panel: a frame and a background around its controls.",
     kPanel, "interfaceLayout", "1/30/1/*", "20/1/*"},
    {"uiLabel", ClassFlag(8, 0, 113, 0), true, Scope::Pack,
     "A label: one text in a font, keyed into the string tables.", kLabel, "interfaceLayout", "1/30/1/*", "20/1/*"},
    {"uiButton", ClassFlag(10, 0, 113, 0), true, Scope::Pack,
     "A button: frame, background, highlighted and selected pictures and a caption.", kButton, "interfaceLayout",
     "1/30/1/*", "20/1/*"},
    {"uiListBox", ClassFlag(21, 0, 113, 0), true, Scope::Pack,
     "A list box: rows in a font with a scroll bar of its own.", kListBox, "interfaceLayout", "1/30/1/*",
     "20/1/* 68/1/*"},
    {"uiVScrollBar", ClassFlag(23, 0, 113, 0), true, Scope::Pack, "A vertical scroll bar drawn from five pictures.",
     kVScrollBar, "interfaceLayout", "1/30/1/*", "20/1/*"},
    {"uiEdit", ClassFlag(25, 0, 113, 0), true, Scope::Pack, "A text input with a caret.", kEdit, "interfaceLayout",
     "1/30/1/*", "20/1/*"},
    {"uiGauge", ClassFlag(26, 0, 113, 0), true, Scope::Pack, "A gauge: health, mana or a minion count.", kGauge,
     "interfaceLayout", "1/30/1/*", "20/1/*"},
    {"uiMemo", ClassFlag(29, 0, 113, 0), true, Scope::Pack, "A memo: several lines of text with a scroll bar.", kMemo,
     "interfaceLayout", "1/30/1/*", "20/1/* 68/1/*"},
    {"uiImage", ClassFlag(30, 0, 113, 0), true, Scope::Pack, "One picture.", kImage, "interfaceLayout", "1/30/1/*",
     "20/1/*"},
    {"uiEffect", ClassFlag(34, 0, 113, 0), true, Scope::Pack, "A particle effect drawn in the window.", kEffect,
     "interfaceLayout", "1/30/1/*", "20/1/*"},
    {"uiModel", ClassFlag(38, 0, 113, 0), true, Scope::Pack, "A 3D model of another pack posed by an animation.",
     kModel, "interfaceLayout", "1/30/1/*", "20/1/*"},
    {"uiTabControl", ClassFlag(42, 0, 113, 0), true, Scope::Pack, "A row of tabs, each with a page of controls.",
     kTabControl, "interfaceLayout", "1/30/1/*", "20/1/* 61/1/*"},
    {"uiHScrollBar", ClassFlag(43, 0, 113, 0), true, Scope::Pack,
     "A horizontal scroll bar: the sliders of the options.", kHScrollBar, "interfaceLayout", "1/30/1/*", "20/1/*"},
};

#undef TH_UI_STYLE_FIELDS
#undef TH_UI_STYLE_COLOURS

} // namespace

std::span<const ClassSchema> interfaceLayouts()
{
    return kClasses;
}

} // namespace th::lab::tables
