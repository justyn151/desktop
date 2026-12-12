import QtQuick
import QtQuick.Window

Image {
    required property string path
    required property string url
    readonly property bool video: false
    readonly property bool ready: status === Image.Ready

    anchors.fill: parent
    opacity: 0
    source: url
    asynchronous: true
    cache: false
    autoTransform: true
    fillMode: Image.PreserveAspectCrop
    // No larger than the display needs.
    sourceSize: Qt.size(Math.ceil(Screen.width * Screen.devicePixelRatio), Math.ceil(Screen.height * Screen.devicePixelRatio))
}
