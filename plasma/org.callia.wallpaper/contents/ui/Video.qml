import QtQuick
import QtMultimedia

// Muted: it has no AudioOutput.
Item {
    id: item
    required property string path
    required property string url
    readonly property bool video: true
    property bool ready: false
    property bool covered: false // Bound by main.qml.
    readonly property bool paused: ready && covered

    anchors.fill: parent
    opacity: 0
    onPausedChanged: paused ? player.pause() : player.play()

    MediaPlayer {
        id: player
        source: item.url
        loops: MediaPlayer.Infinite
        videoOutput: output
        onErrorOccurred: (error, text) => console.warn("callia:", item.path, text)
        Component.onCompleted: play()
    }
    VideoOutput {
        id: output
        anchors.fill: parent
        fillMode: VideoOutput.PreserveAspectCrop
    }
    Connections {
        target: output.videoSink
        enabled: !item.ready
        function onVideoFrameChanged() { item.ready = true }
    }
}
