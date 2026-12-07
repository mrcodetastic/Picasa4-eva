import QtQuick
import QtQuick.Controls

ComboBox {
    id: control

    implicitHeight: Math.max(36, Math.round(36 * appController.uiFontScale))
    leftPadding: 10
    rightPadding: 28
    font.pixelSize: Math.round(13 * appController.uiFontScale)

    contentItem: Text {
        leftPadding: 2
        rightPadding: 4
        text: control.displayText
        font: control.font
        color: control.enabled ? "#0f172a" : "#94a3b8"
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
    }

    indicator: Text {
        x: control.width - width - 10
        y: control.topPadding + (control.availableHeight - height) / 2
        text: "▾"
        font.pixelSize: Math.round(12 * appController.uiFontScale)
        color: control.enabled ? "#475569" : "#94a3b8"
    }

    background: Rectangle {
        radius: 6
        color: control.enabled ? (control.hovered ? "#f8fafc" : "#ffffff") : "#f1f5f9"
        border.color: (control.activeFocus || control.popup.visible)
                      ? "#2563eb"
                      : (control.hovered ? "#94a3b8" : "#cbd5e1")
        border.width: (control.activeFocus || control.popup.visible) ? 1.5 : 1
    }
}
