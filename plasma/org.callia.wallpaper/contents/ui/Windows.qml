import QtQuick
import QtQuick.Window
import org.kde.taskmanager as TaskManager

// Whether a maximized or fullscreen window hides this display.
Item {
    id: item
    property bool covered: false

    function look() {
        let now = false
        for (let i = 0; i < tasks.count && !now; ++i) {
            const index = tasks.index(i, 0)
            now = !tasks.data(index, TaskManager.AbstractTasksModel.IsMinimized)
                && (tasks.data(index, TaskManager.AbstractTasksModel.IsMaximized)
                    || tasks.data(index, TaskManager.AbstractTasksModel.IsFullScreen))
        }
        covered = now
    }

    TaskManager.VirtualDesktopInfo { id: desktops }
    TaskManager.ActivityInfo { id: activities }
    TaskManager.TasksModel {
        id: tasks
        groupMode: TaskManager.TasksModel.GroupDisabled
        filterByVirtualDesktop: true
        virtualDesktop: desktops.currentDesktop
        filterByActivity: true
        activity: activities.currentActivity
        filterByScreen: true
        screenGeometry: Qt.rect(item.Screen.virtualX, item.Screen.virtualY, item.Screen.width, item.Screen.height)
        onDataChanged: Qt.callLater(item.look)
        onCountChanged: Qt.callLater(item.look)
        onModelReset: Qt.callLater(item.look)
    }
    Component.onCompleted: look()
}
