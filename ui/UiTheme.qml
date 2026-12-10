import QtQuick

QtObject {
    required property var appearance
    readonly property var look: appearance.nativeLook || ({})
    readonly property bool darkMode: appearance.theme !== "light"
    readonly property int sizeStep: appearance.uiSize === "roomy" ? 2 : appearance.uiSize === "compact" || appearance.uiSize === "dense" ? 0 : 1
    readonly property int bodySize: [14, 16, 18][sizeStep]
    readonly property int captionSize: [12, 14, 16][sizeStep]
    readonly property int displaySize: [24, 28, 32][sizeStep]
    readonly property int controlHeight: [32, 36, 40][sizeStep]
    readonly property bool tactile: (look.style || appearance.uiStyle) === "tactile"
    readonly property bool rounded: look.rounded !== false
    readonly property real controlRadius: rounded ? tone("controlRadius", tactile ? 6 : 5) : 0
    readonly property real cardRadius: rounded ? tone("cardRadius", 8) : 0
    readonly property color page: tone("page", tactile ? darkMode ? "#2a2a2d" : "#f3efe9" : darkMode ? "#191919" : "#f9f9f9")
    readonly property color surface: tactile ? darkMode ? "#333336" : "#fcfaf7" : tone("layer", darkMode ? "#222222" : "#ffffff")
    readonly property color control: tone("control", tactile ? darkMode ? "#55555b" : "#ffffff" : darkMode ? "#2a2a2a" : "#f0f0f0")
    readonly property color hover: tone("controlHover", tactile ? control : darkMode ? "#313131" : "#e8e8e8")
    readonly property color line: tone("divider", darkMode ? "#3a3a3a" : "#d9d9d9")
    readonly property color controlEdge: tone("controlBorder", line)
    readonly property color ink: tone("text", tactile ? darkMode ? "#f3f1ed" : "#1f1b16" : darkMode ? "#eeeeee" : "#202020")
    readonly property color muted: tone("subtext", tactile ? darkMode ? "#c9c4bc" : "#554f46" : darkMode ? "#b4b4b4" : "#646464")
    readonly property color faint: tone("faint", tactile ? darkMode ? "#b0aba3" : "#6b645a" : darkMode ? "#8a8a8a" : "#7a7a7a")
    readonly property color accent: tone("accent", tactile ? darkMode ? "#ffa36b" : "#b13d08" : darkMode ? "#ffa057" : "#cc4e00")
    readonly property color accentFill: tone("accentFill", tactile ? "#c2410c" : "#c44d00")
    readonly property color accentText: tone("accentText", "#ffffff")
    readonly property color textSelection: tone("textSelection", Qt.rgba(accent.r, accent.g, accent.b, 0.3))
    readonly property color danger: tone("danger", darkMode ? "#ff9592" : "#ce2c31")
    readonly property color success: tone("success", darkMode ? "#3dd68c" : "#218358")
    readonly property real disabledOpacity: tactile ? 1 : 0.4
    readonly property int menuItemHeight: (tactile ? 34 : 36) + (sizeStep === 0 ? -6 : sizeStep === 2 ? 4 : 0)
    readonly property int menuPadding: tone("menuPadding", tactile ? 6 : 4)
    readonly property real menuRadius: rounded ? tone("menuRadius", 8) : 0
    readonly property real menuItemRadius: rounded ? tone("menuItemRadius", 4) : 0
    readonly property color menuBackground: tone("menuBackground", tactile ? darkMode ? "#3b3b3f" : "#fffefc" : surface)
    readonly property color menuHover: tone("menuHover", hover)
    readonly property color menuEdge: tone("menuEdge", controlEdge)
    function tone(name, fallback) { return look[name] === undefined ? fallback : look[name] }
}
