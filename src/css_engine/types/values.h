#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace hound::css {

// --- Length -----------------------------------------------------------------

enum class LengthUnit {
    Px,
    Em,
    Rem,
    Percent,
    Auto,
    None,
    Normal,      // for line-height
    Number,      // unitless multiplier (line-height, etc.)
    Ex,
    Ch,
    Vw,
    Vh,
    Vmin,
    Vmax,
    Cm,
    Mm,
    In,
    Pt,
    Pc,
    Cap,         // CSS Values 4
    Ic,
    Lh,
    Rlh,
};

struct Length {
    LengthUnit unit = LengthUnit::Auto;
    float value = 0.0f;

    static Length px(float v) { return {LengthUnit::Px, v}; }
    static Length em(float v) { return {LengthUnit::Em, v}; }
    static Length rem(float v) { return {LengthUnit::Rem, v}; }
    static Length percent(float v) { return {LengthUnit::Percent, v}; }
    static Length auto_() { return {LengthUnit::Auto, 0}; }
    static Length none() { return {LengthUnit::None, 0}; }
    static Length normal() { return {LengthUnit::Normal, 0}; }
    static Length number(float v) { return {LengthUnit::Number, v}; }

    bool is_absolute() const { return unit == LengthUnit::Px; }
    bool is_relative() const { return unit == LengthUnit::Em || unit == LengthUnit::Rem; }
    bool is_percent() const { return unit == LengthUnit::Percent; }
    bool is_auto() const { return unit == LengthUnit::Auto; }
    bool is_none() const { return unit == LengthUnit::None; }
};

inline bool operator==(const Length& a, const Length& b) {
    return a.unit == b.unit && a.value == b.value;
}

// --- Color ------------------------------------------------------------------

struct Color {
    uint8_t r = 0, g = 0, b = 0, a = 255;

    constexpr Color() = default;
    constexpr Color(uint8_t r_, uint8_t g_, uint8_t b_, uint8_t a_ = 255)
        : r(r_), g(g_), b(b_), a(a_) {}

    static Color rgb(uint8_t r, uint8_t g, uint8_t b) { return {r, g, b, 255}; }
    static Color rgba(uint8_t r, uint8_t g, uint8_t b, uint8_t a) { return {r, g, b, a}; }
    static Color transparent() { return {0, 0, 0, 0}; }
};

inline bool operator==(const Color& a, const Color& b) {
    return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a;
}

// --- Angle / Time / Frequency / Resolution ----------------------------------

struct Angle { float value = 0; enum class Unit { Deg, Grad, Rad, Turn } unit = Unit::Deg; };
struct Time { float value = 0; enum class Unit { S, Ms } unit = Unit::Ms; };
struct Frequency { float value = 0; enum class Unit { Hz, Khz } unit = Unit::Hz; };
struct Resolution { float value = 0; enum class Unit { Dpi, Dpcm, Dppx } unit = Unit::Dpi; };

// --- Generic CSS Value (for custom properties, var()) -----------------------

using CssValue = std::variant<
    std::monostate,           // unset/initial/inherit
    Length,
    Color,
    std::string,              // ident, string, url, custom-ident
    int,                      // integer
    float,                    // number
    Angle,
    Time,
    Frequency,
    Resolution
>;

// --- Font -------------------------------------------------------------------

enum class FontWeight { Normal = 400, Bold = 700, Bolder, Lighter,
    W100=100, W200=200, W300=300, W400=400, W500=500, W600=600, W700=700, W800=800, W900=900 };
enum class FontStyle { Normal, Italic, Oblique };
enum class FontStretch { UltraCondensed, ExtraCondensed, Condensed, SemiCondensed,
    Normal, SemiExpanded, Expanded, ExtraExpanded, UltraExpanded };
enum class FontVariant { Normal, SmallCaps };

struct FontFamily {
    std::vector<std::string> families;  // ["Helvetica", "Arial", "sans-serif"]
};

struct FontFace {
    FontFamily family;
    FontWeight weight = FontWeight::Normal;
    FontStyle style = FontStyle::Normal;
    FontStretch stretch = FontStretch::Normal;
    std::string src;           // url() or local()
    std::optional<std::string> unicode_range;
};

// --- Background -------------------------------------------------------------

enum class BackgroundRepeat { Repeat, RepeatX, RepeatY, NoRepeat, Space, Round };
enum class BackgroundPosition { Left, Center, Right, Top, Bottom, Percent, Length };
enum class BackgroundSize { Auto, Cover, Contain, Length, Percent };
enum class BackgroundAttachment { Scroll, Fixed, Local };
enum class BackgroundOrigin { BorderBox, PaddingBox, ContentBox };
enum class BackgroundClip { BorderBox, PaddingBox, ContentBox, Text };

struct BackgroundLayer {
    std::optional<Color> color;
    std::optional<std::string> image;        // url()
    BackgroundRepeat repeat = BackgroundRepeat::Repeat;
    BackgroundPosition position = BackgroundPosition::Percent;  // 0% 0%
    BackgroundSize size = BackgroundSize::Auto;
    BackgroundAttachment attachment = BackgroundAttachment::Scroll;
    BackgroundOrigin origin = BackgroundOrigin::PaddingBox;
    BackgroundClip clip = BackgroundClip::BorderBox;
};

// --- Border -----------------------------------------------------------------

enum class BorderStyle { None, Hidden, Dotted, Dashed, Solid, Double, Groove, Ridge, Inset, Outset };

struct BorderSide {
    Length width = Length::px(0);
    BorderStyle style = BorderStyle::None;
    Color color = Color::rgb(0,0,0);
};

// --- Box --------------------------------------------------------------------

enum class BoxSizing { ContentBox, BorderBox };
enum class Display {
    Inline, Block, Flex, InlineFlex, InlineBlock, Grid, InlineGrid,
    Table, InlineTable, TableRow, TableCell, TableCaption,
    TableColumnGroup, TableColumn, TableHeaderGroup, TableFooterGroup, TableRowGroup,
    FlowRoot, ListItem, RunIn, Contents, None
};
enum class Position { Static, Relative, Absolute, Fixed, Sticky };
enum class Float { None, Left, Right };
enum class Clear { None, Left, Right, Both };
enum class Overflow { Visible, Hidden, Scroll, Auto, Clip };
enum class Visibility { Visible, Hidden, Collapse };

// --- Flexbox ----------------------------------------------------------------

enum class FlexDirection { Row, RowReverse, Column, ColumnReverse };
enum class FlexWrap { NoWrap, Wrap, WrapReverse };
enum class JustifyContent { FlexStart, FlexEnd, Center, SpaceBetween, SpaceAround, SpaceEvenly, Stretch };
enum class AlignItems { FlexStart, FlexEnd, Center, Baseline, Stretch };
enum class AlignContent { FlexStart, FlexEnd, Center, SpaceBetween, SpaceAround, SpaceEvenly, Stretch };
enum class AlignSelf { Auto, FlexStart, FlexEnd, Center, Baseline, Stretch };

// --- Text -------------------------------------------------------------------

enum class TextAlign { Left, Right, Center, Justify, Start, End, MatchParent };
// Bit flags: a declaration may combine several lines ("underline line-through")
enum class TextDecorationLine {
    None = 0,
    Underline = 1,
    Overline = 2,
    LineThrough = 4,
    Blink = 8
};
enum class TextDecorationStyle { Solid, Double, Dotted, Dashed, Wavy };
enum class TextTransform { None, Capitalize, Uppercase, Lowercase, FullWidth, FullSizeKana };
enum class WhiteSpace { Normal, Pre, PreWrap, PreLine, BreakSpaces, Nowrap };
enum class WordBreak { Normal, BreakAll, KeepAll, BreakWord };
enum class OverflowWrap { Normal, BreakWord, Anywhere };
enum class WritingMode { HorizontalTb, VerticalRl, VerticalLr, SidewaysRl, SidewaysLr };
enum class Direction { Ltr, Rtl };
enum class UnicodeBidi { Normal, Embed, Isolate, BidiOverride, IsolateOverride, Plaintext };

// --- List -------------------------------------------------------------------

enum class ListStyleType {
    None, Disc, Circle, Square,
    Decimal, DecimalLeadingZero,
    LowerRoman, UpperRoman,
    LowerAlpha, UpperAlpha,
    LowerGreek, LowerLatin, UpperLatin,
    Armenian, Georgian,
    CjkIdeographic, Hiragana, Katakana, HiraganaIroha, KatakanaIroha
};
enum class ListStylePosition { Outside, Inside };

// --- Table ------------------------------------------------------------------

enum class BorderCollapse { Separate, Collapse };
enum class TableLayout { Auto, Fixed };
enum class CaptionSide { Top, Bottom };
enum class EmptyCells { Show, Hide };

// --- UI ---------------------------------------------------------------------

enum class Cursor { Auto, Default, None, ContextMenu, Help, Pointer, Progress, Wait,
    Cell, Crosshair, Text, VerticalText, Alias, Copy, Move, NoDrop, NotAllowed,
    Grab, Grabbing, EResize, NResize, NeResize, NwResize, SResize, SeResize, SwResize, WResize,
    EwResize, NsResize, NeswResize, NwseResize, ColResize, RowResize, AllScroll, ZoomIn, ZoomOut };
enum class Resize { None, Both, Horizontal, Vertical, Block, Inline };
enum class UserSelect { Auto, None, Text, All, Contain };

// --- Generated Content ------------------------------------------------------

struct CounterStyle {
    std::string name;
    std::string system;        // cyclic, numeric, alphabetic, symbolic, additive, fixed
    std::vector<std::string> symbols;
    std::string suffix = ".";
    std::string prefix = "";
    int range_start = -999999;
    int range_end = 999999;
    std::string fallback;
};

// --- Misc -------------------------------------------------------------------

enum class ObjectFit { Fill, Contain, Cover, None, ScaleDown };
enum class ObjectPosition { Percent, Length };

// --- Declaration ------------------------------------------------------------

struct Declaration {
    std::string property;      // canonical kebab-case name
    CssValue value;
    bool important = false;
    std::string source_url;    // for source maps
    int line = 0, column = 0;
};

// --- Rule -------------------------------------------------------------------

enum class SelectorCombinator {
    None,               // compound: no combinator between components
    Descendant,         // ' '
    Child,              // '>'
    NextSibling,        // '+'
    SubsequentSibling,  // '~'
    Column              // '||'
};

struct SelectorComponent {
    enum class Type {
        Universal, Tag, Class, Id,
        Attribute,    // [attr], [attr=val], [attr~=val], etc.
        PseudoClass,  // :hover, :nth-child(2), :not(...)
        PseudoElement // ::before, ::after, ::first-line
    } type = Type::Universal;

    std::string value;           // tag name, class name, attr name, pseudo name
    std::string attr_value;      // for attribute selectors
    std::string attr_operator;   // "=", "~=", "|=", "^=", "$=", "*=", "|="
    bool attr_case_insensitive = false;
    std::vector<SelectorComponent> pseudo_args;  // for :not(), :is(), :where(), :has()
    SelectorCombinator combinator = SelectorCombinator::None;
};

struct Selector {
    std::vector<SelectorComponent> components;
    int specificity = 0;         // (a,b,c) -> a*10000 + b*100 + c
    std::string raw;             // original selector text for debugging
};

struct Rule {
    std::vector<Selector> selectors;
    std::vector<Declaration> declarations;
    std::string source_url;
    int line = 0, column = 0;
    bool is_important_rule = false;  // @layer, !important at rule level
};

// --- At-Rules ---------------------------------------------------------------

enum class AtRuleType {
    Import, Media, Supports, FontFace, Keyframes, Page,
    Layer, Property, Container, Namespace, Charset, Viewport,
    CounterStyle, FontFeatureValues, ColorProfile
};

struct AtRule {
    AtRuleType type;
    std::string name;            // "@media", "@import", etc.
    std::string prelude;         // media query, layer name, etc.
    std::vector<Rule> rules;     // nested rules
    std::vector<Declaration> declarations;  // for @font-face, @property, etc.
    std::string source_url;
    int line = 0, column = 0;
};

// --- Stylesheet -------------------------------------------------------------

struct Stylesheet {
    std::vector<Rule> rules;
    std::vector<AtRule> at_rules;
    std::vector<std::string> imports;  // @import urls (unresolved)
    std::string source_url;
    std::string source_map_url;
};

// --- Media Query ------------------------------------------------------------

enum class MediaFeatureType { Width, Height, AspectRatio, Orientation, Resolution,
    Color, ColorIndex, Monochrome, Scan, Grid, PrefersColorScheme, PrefersReducedMotion,
    PrefersContrast, InvertedColors, Hover, Pointer, AnyHover, AnyPointer, Update, Scripting };

struct MediaFeature {
    MediaFeatureType type;
    std::string name;
    std::optional<CssValue> value;  // null = boolean (feature present)
    bool prefix_min = false;
    bool prefix_max = false;
};

struct MediaCondition {
    enum class Type { Not, And, Or, Feature } type = Type::Feature;
    std::optional<MediaFeature> feature;
    std::vector<MediaCondition> conditions;
};

struct MediaQuery {
    std::string modifier;  // "not", "only"
    std::string media_type;  // "screen", "print", "all", "speech"
    MediaCondition condition;
};

// --- Supports ---------------------------------------------------------------

struct SupportsCondition {
    enum class Type { Not, And, Or, Declaration, Selector } type = Type::Declaration;
    std::optional<Declaration> declaration;
    std::optional<Selector> selector;
    std::vector<SupportsCondition> conditions;
};

} // namespace hound::css