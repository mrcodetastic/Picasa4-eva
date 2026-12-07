import QtQuick
import QtQuick.Controls

TextField {
    id: control
    property bool invalid: false

    implicitHeight: Math.max(38, Math.round(38 * appController.uiFontScale))
    leftPadding: 12
    rightPadding: 12
    topPadding: 8
    bottomPadding: 8
    verticalAlignment: TextInput.AlignVCenter
    selectByMouse: true
    font.pixelSize: Math.round(13 * appController.uiFontScale)
    color: "#0f172a"
    placeholderTextColor: "#94a3b8"

    background: Rectangle {
        radius: 6
        color: control.enabled ? "#ffffff" : "#f1f5f9"
        border.color: control.invalid
                      ? "#ef4444"
                      : (control.activeFocus ? "#2563eb" : "#cbd5e1")
        border.width: (control.activeFocus || control.invalid) ? 1.5 : 1
    }
}
