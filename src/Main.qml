import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

ApplicationWindow {
    id: win
    width: 760
    height: 720
    minimumWidth: 560
    minimumHeight: 480
    visible: true
    title: qsTr("Mic Check")
    color: "#0e0e10"

    Material.theme: Material.Dark
    Material.accent: theme.accent
    Material.roundedScale: theme.radius

    readonly property color errorColor: "#f2555a"
    readonly property color warningColor: "#f5a524"
    readonly property color okColor: "#3fb950"
    readonly property color mutedText: "#9a9aa2"
    readonly property color panel: "#17171a"

    function severityColor(severity) {
        return severity === "error" ? errorColor
             : severity === "warning" ? warningColor
             : severity === "ok" ? okColor : mutedText
    }
    function severityMark(severity) {
        return severity === "error" ? "✕" : severity === "warning" ? "!" : severity === "ok" ? "✓" : "…"
    }
    function runFix(finding) {
        if (finding.confirm) {
            confirmDialog.finding = finding
            confirmDialog.open()
        } else {
            backend.fix(finding.id)
        }
    }

    readonly property int fixableCount: {
        let count = 0
        for (const f of backend.findings)
            if ((f.severity === "error" || f.severity === "warning") && f.fix.length > 0
                    && !f.confirm && f.fix[0] !== "systemctl")
                count++
        return count
    }

    property bool helpVisible: false

    Shortcut { sequence: "?"; context: Qt.ApplicationShortcut; onActivated: win.helpVisible = !win.helpVisible }
    Shortcut { sequence: "Esc"; context: Qt.ApplicationShortcut; enabled: win.helpVisible; onActivated: win.helpVisible = false }
    Shortcut { sequence: "Q"; context: Qt.ApplicationShortcut; onActivated: Qt.quit() }
    Shortcut { sequence: "Space"; context: Qt.ApplicationShortcut; onActivated: meter.toggle() }
    Shortcut { sequence: "F"; context: Qt.ApplicationShortcut; onActivated: backend.fixAll() }
    Shortcut { sequence: "R"; context: Qt.ApplicationShortcut; onActivated: backend.refresh() }

    // Right-to-left languages mirror the window; the Translator sets the
    // application's layout direction.
    Item {
        anchors.fill: parent
        LayoutMirroring.enabled: Qt.application.layoutDirection === Qt.RightToLeft
        LayoutMirroring.childrenInherit: true

        ColumnLayout {
            anchors.fill: parent
            anchors.margins: 24
            spacing: 18

            // Verdict
            RowLayout {
                Layout.fillWidth: true
                spacing: 16

                Rectangle {
                    Layout.preferredWidth: 56
                    Layout.preferredHeight: 56
                    radius: 28
                    color: Qt.alpha(backend.status === "checking" ? win.mutedText : win.severityColor(backend.status), 0.18)
                    Text {
                        anchors.centerIn: parent
                        text: backend.status === "checking" ? "…" : win.severityMark(backend.status)
                        color: backend.status === "checking" ? win.mutedText : win.severityColor(backend.status)
                        font.pixelSize: 26
                        font.bold: true
                    }
                }

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 2
                    Label {
                        Layout.fillWidth: true
                        text: backend.headline
                        font.pixelSize: 22
                        font.bold: true
                        wrapMode: Text.Wrap
                    }
                    Label {
                        Layout.fillWidth: true
                        text: backend.status === "ok"
                              ? qsTr("Nothing on this computer stops calls from hearing you.")
                              : backend.status === "checking" ? ""
                              : qsTr("Fix the items below, then rejoin the call or reload its page.")
                        color: win.mutedText
                        wrapMode: Text.Wrap
                    }
                }

                ActionButton {
                    visible: win.fixableCount > 0
                    primary: true
                    text: qsTr("Fix all")
                    onClicked: backend.fixAll()
                }
            }

            // Default microphone and live level
            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: micColumn.implicitHeight + 32
                color: win.panel
                radius: theme.radius

                ColumnLayout {
                    id: micColumn
                    anchors.fill: parent
                    anchors.margins: 16
                    spacing: 12

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 12
                        Label {
                            text: qsTr("Microphone")
                            color: win.mutedText
                        }
                        ComboBox {
                            id: sourceBox
                            Layout.fillWidth: true
                            model: backend.sources
                            textRole: "description"
                            valueRole: "name"
                            currentIndex: {
                                for (let i = 0; i < backend.sources.length; ++i)
                                    if (backend.sources[i].isDefault)
                                        return i
                                return -1
                            }
                            displayText: currentIndex < 0 ? qsTr("None") : currentText
                            onActivated: index => backend.setDefaultSource(backend.sources[index].name)
                        }
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 12

                        Rectangle {
                            Layout.fillWidth: true
                            Layout.preferredHeight: 12
                            radius: Math.min(4, theme.radius)
                            color: "#26262b"
                            Rectangle {
                                width: parent.width * meter.level
                                height: parent.height
                                radius: parent.radius
                                color: meter.level > 0.92 ? win.errorColor : theme.accent
                                Behavior on width { NumberAnimation { duration: 60 } }
                            }
                        }

                        ActionButton {
                            primary: meter.running
                            text: meter.running ? qsTr("Stop test") : qsTr("Test")
                            onClicked: meter.toggle()
                        }
                    }

                    Label {
                        Layout.fillWidth: true
                        visible: !meter.running && !meter.heard && !meter.silent && meter.error === ""
                        text: qsTr("Press Space and say something to check that sound comes through.")
                        color: win.mutedText
                        font.pixelSize: 13
                        wrapMode: Text.Wrap
                    }
                }
            }

            // Checklist
            ListView {
                id: list
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                spacing: 8
                model: backend.findings
                boundsBehavior: Flickable.StopAtBounds
                ScrollBar.vertical: ScrollBar {}

                header: Item {
                    width: list.width
                    height: recorderColumn.visible ? recorderColumn.implicitHeight + 12 : 0
                    ColumnLayout {
                        id: recorderColumn
                        width: parent.width
                        visible: backend.recorders.length > 0
                        spacing: 4
                        Label {
                            text: qsTr("Recording now")
                            color: win.mutedText
                            font.pixelSize: 13
                            font.bold: true
                        }
                        Repeater {
                            model: backend.recorders
                            Label {
                                required property var modelData
                                Layout.fillWidth: true
                                elide: Text.ElideRight
                                text: (modelData.paused ? qsTr("%1 from %2 (paused)") : qsTr("%1 from %2"))
                                          .arg(modelData.application).arg(modelData.source)
                                color: modelData.muted ? win.errorColor : "white"
                            }
                        }
                    }
                }

                delegate: Rectangle {
                    id: row
                    required property var modelData
                    width: list.width
                    height: rowLayout.implicitHeight + 20
                    radius: theme.radius
                    color: win.panel
                    border.width: modelData.severity === "error" ? 1 : 0
                    border.color: Qt.alpha(win.errorColor, 0.5)

                    RowLayout {
                        id: rowLayout
                        anchors.fill: parent
                        anchors.margins: 10
                        spacing: 12

                        Rectangle {
                            Layout.alignment: Qt.AlignTop
                            Layout.preferredWidth: 24
                            Layout.preferredHeight: 24
                            radius: 12
                            color: Qt.alpha(win.severityColor(row.modelData.severity), 0.18)
                            Text {
                                anchors.centerIn: parent
                                text: win.severityMark(row.modelData.severity)
                                color: win.severityColor(row.modelData.severity)
                                font.pixelSize: 13
                                font.bold: true
                            }
                        }

                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 2
                            Label {
                                Layout.fillWidth: true
                                text: row.modelData.title
                                font.bold: row.modelData.severity !== "ok"
                                wrapMode: Text.Wrap
                            }
                            Label {
                                Layout.fillWidth: true
                                visible: text !== ""
                                text: row.modelData.detail
                                color: win.mutedText
                                font.pixelSize: 13
                                wrapMode: Text.Wrap
                            }
                            Repeater {
                                model: row.modelData.severity === "ok" ? [] : row.modelData.steps
                                RowLayout {
                                    required property string modelData
                                    required property int index
                                    Layout.fillWidth: true
                                    Layout.topMargin: index === 0 ? 6 : 0
                                    spacing: 8
                                    Rectangle {
                                        Layout.alignment: Qt.AlignTop
                                        Layout.preferredWidth: 18
                                        Layout.preferredHeight: 18
                                        radius: 9
                                        color: "#2a2a30"
                                        Label {
                                            anchors.centerIn: parent
                                            text: (index + 1).toLocaleString(Qt.locale(), 'f', 0)
                                            font.pixelSize: 11
                                            font.bold: true
                                        }
                                    }
                                    Label {
                                        Layout.fillWidth: true
                                        text: modelData
                                        font.pixelSize: 13
                                        wrapMode: Text.Wrap
                                    }
                                }
                            }
                        }

                        ActionButton {
                            Layout.alignment: Qt.AlignVCenter
                            visible: row.modelData.fixLabel !== "" && row.modelData.severity !== "ok"
                            text: row.modelData.fixLabel
                            primary: row.modelData.severity === "error"
                            onClicked: win.runFix(row.modelData)
                        }
                    }
                }
            }

            // Footer
            RowLayout {
                Layout.fillWidth: true
                Label {
                    Layout.fillWidth: true
                    text: backend.message
                    color: win.errorColor
                    elide: Text.ElideRight
                }
                Label {
                    text: qsTr("? for shortcuts")
                    color: win.mutedText
                    font.pixelSize: 12
                }
            }
        }

        // Shortcut overlay
        Rectangle {
            anchors.fill: parent
            visible: win.helpVisible
            color: Qt.alpha("#000000", 0.7)
            MouseArea { anchors.fill: parent; onClicked: win.helpVisible = false }

            Rectangle {
                anchors.centerIn: parent
                width: helpGrid.implicitWidth + 48
                height: helpGrid.implicitHeight + 48
                radius: theme.radius
                color: win.panel

                GridLayout {
                    id: helpGrid
                    anchors.centerIn: parent
                    columns: 2
                    columnSpacing: 24
                    rowSpacing: 10
                    Repeater {
                        model: [
                            ["Space", qsTr("Start or stop the sound test")],
                            ["F", qsTr("Fix everything that can be fixed safely")],
                            ["R", qsTr("Check again")],
                            ["?", qsTr("Show or hide shortcuts")],
                            ["Q", qsTr("Quit")]
                        ]
                        delegate: Item {
                            required property var modelData
                            required property int index
                            Layout.column: 0
                            Layout.row: index
                            implicitWidth: keyLabel.implicitWidth + 16
                            implicitHeight: keyLabel.implicitHeight + 8
                            Rectangle {
                                anchors.fill: parent
                                radius: Math.min(4, theme.radius)
                                color: "#26262b"
                            }
                            Label { id: keyLabel; anchors.centerIn: parent; text: modelData[0]; font.bold: true }
                        }
                    }
                    Repeater {
                        model: [
                            qsTr("Start or stop the sound test"),
                            qsTr("Fix everything that can be fixed safely"),
                            qsTr("Check again"),
                            qsTr("Show or hide shortcuts"),
                            qsTr("Quit")
                        ]
                        delegate: Label {
                            required property var modelData
                            required property int index
                            Layout.column: 1
                            Layout.row: index
                            text: modelData
                        }
                    }
                }
            }
        }
    }

    Dialog {
        id: confirmDialog
        property var finding: ({})
        anchors.centerIn: parent
        modal: true
        title: finding.fixLabel ?? ""
        standardButtons: Dialog.Ok | Dialog.Cancel
        Material.roundedScale: theme.radius
        Label {
            width: Math.min(420, win.width - 96)
            wrapMode: Text.Wrap
            text: qsTr("This closes the program, and any unsaved work in it is lost.")
        }
        onAccepted: backend.fix(finding.id)
    }
}
