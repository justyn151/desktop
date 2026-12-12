// callia-picker's wallpaper as Plasma's own, for [wallpaper] backend = plasma:
// under the desktop's icons and selection. callia-picker writes its
// configuration (src/wallpaper.c): Shared is a path, Own an object of paths by
// display, Pause whether a video stops under a maximized or fullscreen window.
import QtQuick
import QtQuick.Window
import org.kde.plasma.plasmoid

WallpaperItem {
    id: root

    readonly property string path: {
        let own = {}
        try { own = JSON.parse(configuration.Own || "{}") } catch (error) { }
        return own[Screen.name] || configuration.Shared || ""
    }
    readonly property bool covered: windows.item ? windows.item.covered : false
    property var shown: null // The picture or video on top, once it can be seen.

    function change() {
        if (!path || (pending && pending.path === path))
            return
        if (pending)
            pending.destroy()
        pending = null
        if (shown && shown.path === path)
            return
        const video = /\.(mp4|webm|mkv|mov|m4v|avi|gif)$/i.test(path)
        const component = Qt.createComponent(video ? "Video.qml" : "Picture.qml")
        if (component.status !== Component.Ready) { // Without QtMultimedia, say.
            console.warn("callia:", component.errorString())
            return
        }
        pending = component.createObject(stage, {
            path: path, url: "file://" + path.split("/").map(encodeURIComponent).join("/")
        })
        if (video)
            pending.covered = Qt.binding(() => root.covered)
        if (pending.ready)
            reveal()
    }
    property var pending: null
    // The new one is there: it fades in over the last, which then goes.
    function reveal() {
        const old = shown
        shown = pending
        pending = null
        fade.stop()
        for (const child of Array.from(stage.children)) {
            if (child !== shown && child !== old)
                child.destroy()
        }
        if (old)
            old.opacity = 1
        fade.old = old
        fade.target = shown
        fade.start()
        root.loading = false
    }
    Connections {
        target: root.pending
        ignoreUnknownSignals: true
        function onReadyChanged() { if (root.pending && root.pending.ready) root.reveal() }
    }

    onPathChanged: change()
    Component.onCompleted: {
        change()
        loading = false
    }

    Rectangle { anchors.fill: parent; color: "black" }
    Item { id: stage; anchors.fill: parent; clip: true }

    NumberAnimation {
        id: fade
        property var old: null
        property: "opacity"; from: 0; to: 1; duration: 600; easing.type: Easing.OutCubic
        onFinished: {
            if (old)
                old.destroy()
            old = null
        }
    }

    // Apart: without Plasma's task manager a video only never stops.
    Loader {
        id: windows
        active: root.configuration.Pause && root.shown !== null && root.shown.video
        source: "Windows.qml"
    }
}
