import QtQuick
import QtQuick.Controls

Button {
    id: control
    // "secondary" (default), "primary", "danger", "dangerOutline"
    property string variant: "secondary"

    implicitHeight: Math.max(34, Math.round(34 * appController.uiFontScale))
    leftPadding: 14
    rightPadding: 14
    topPadding: 7
    bottomPadding: 7
    hoverEnabled: true
    font.pixelSize: Math.round(13 * appController.uiFontScale)
    font.bold: variant === "primary" || variant === "danger"

    contentItem: Label {
        text: control.text
        font: control.font
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
        color: {
            if (!control.enabled) {
                return (control.variant === "primary" || control.variant === "danger") ? "#94a3b8" : "#94a3b8"
            }
            if (control.variant === "primary" || control.variant === "danger") return "#ffffff"
            if (control.variant === "dangerOutline") return control.hovered ? "#b91c1c" : "#475569"
            return "#1e293b"
        }
    }

    background: Rectangle {
        radius: 6
        color: {
            if (!control.enabled) {
                return (control.variant === "primary" || control.variant === "danger") ? "#e2e8f0" : "#f1f5f9"
            }
            if (control.variant === "primary") {
                return control.pressed ? "#1d4ed8" : (control.hovered ? "#1e40af" : "#2563eb")
            }
            if (control.variant === "danger") {
                return control.pressed ? "#991b1b" : (control.hovered ? "#b91c1c" : "#dc2626")
            }
            if (control.variant === "dangerOutline") {
                return control.pressed ? "#fee2e2" : (control.hovered ? "#fef2f2" : "#ffffff")
            }
            return control.pressed ? "#e2e8f0" : (control.hovered ? "#f1f5f9" : "#ffffff")
        }
        border.color: {
            if (!control.enabled) return "#cbd5e1"
            if (control.variant === "primary" || control.variant === "danger") return "transparent"
            if (control.variant === "dangerOutline") return control.hovered ? "#fca5a5" : "#cbd5e1"
            return control.hovered ? "#94a3b8" : "#cbd5e1"
        }
        border.width: (control.variant === "primary" || control.variant === "danger") ? 0 : 1
    }
}
