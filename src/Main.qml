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

    // 0: the microphone, 1: speakers and headphones.
    property int page: 0
    readonly property bool onOutput: page === 1
    readonly property string pageStatus: onOutput ? backend.outputStatus : backend.status
    readonly property var pageFindings: onOutput ? backend.outputFindings : backend.findings

    function fixable(findings) {
        let count = 0
        for (const f of findings)
            if ((f.severity === "error" || f.severity === "warning") && f.fix.length > 0
                    && !f.confirm && ["systemctl", "pkexec", "kill"].indexOf(f.fix[0]) < 0)
                count++
        return count
    }
    readonly property int fixableCount: fixable(pageFindings)

    function toggleTest() {
        if (onOutput)
            speakerTest.toggle()
        else
            meter.toggle()
    }

    property bool helpVisible: false

    Shortcut { sequence: "?"; context: Qt.ApplicationShortcut; onActivated: win.helpVisible = !win.helpVisible }
    Shortcut { sequence: "Esc"; context: Qt.ApplicationShortcut; enabled: win.helpVisible; onActivated: win.helpVisible = false }
    Shortcut { sequence: "Q"; context: Qt.ApplicationShortcut; onActivated: Qt.quit() }
    Shortcut { sequence: "Space"; context: Qt.ApplicationShortcut; onActivated: win.toggleTest() }
    Shortcut { sequence: "F"; context: Qt.ApplicationShortcut; onActivated: backend.fixAll(win.onOutput ? "output" : "input") }
    Shortcut { sequence: "1"; context: Qt.ApplicationShortcut; onActivated: win.page = 0 }
    Shortcut { sequence: "2"; context: Qt.ApplicationShortcut; onActivated: win.page = 1 }
    Shortcut { sequence: "Y"; context: Qt.ApplicationShortcut; enabled: speakerTest.asking; onActivated: speakerTest.answer(true) }
    Shortcut { sequence: "N"; context: Qt.ApplicationShortcut; enabled: speakerTest.asking; onActivated: speakerTest.answer(false) }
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

            // Microphone or sound output, each with the worst of its findings
            Row {
                Layout.fillWidth: true
                spacing: 8
                Repeater {
                    model: [
                        { label: qsTr("Microphone"), status: backend.status },
                        { label: qsTr("Speakers"), status: backend.outputStatus }
                    ]
                    delegate: Rectangle {
                        required property var modelData
                        required property int index
                        readonly property bool current: win.page === index
                        width: tabRow.implicitWidth + 28
                        height: 34
                        radius: Math.min(17, theme.radius * 2)
                        color: current ? "#26262b" : tabMouse.containsMouse ? "#1d1d21" : "transparent"
                        border.width: current ? 1 : 0
                        border.color: "#3a3a42"
                        Row {
                            id: tabRow
                            anchors.centerIn: parent
                            spacing: 8
                            Rectangle {
                                anchors.verticalCenter: parent.verticalCenter
                                width: 8; height: 8; radius: 4
                                color: modelData.status === "checking" ? win.mutedText : win.severityColor(modelData.status)
                            }
                            Label {
                                text: modelData.label
                                font.bold: current
                                color: current ? "white" : win.mutedText
                            }
                        }
                        MouseArea {
                            id: tabMouse
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: win.page = index
                        }
                    }
                }
            }

            // Verdict
            RowLayout {
                Layout.fillWidth: true
                spacing: 16

                Rectangle {
                    Layout.preferredWidth: 56
                    Layout.preferredHeight: 56
                    radius: 28
                    color: Qt.alpha(win.pageStatus === "checking" ? win.mutedText : win.severityColor(win.pageStatus), 0.18)
                    Text {
                        anchors.centerIn: parent
                        text: win.pageStatus === "checking" ? "…" : win.severityMark(win.pageStatus)
                        color: win.pageStatus === "checking" ? win.mutedText : win.severityColor(win.pageStatus)
                        font.pixelSize: 26
                        font.bold: true
                    }
                }

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 2
                    Label {
                        Layout.fillWidth: true
                        text: win.onOutput ? backend.outputHeadline : backend.headline
                        font.pixelSize: 22
                        font.bold: true
                        wrapMode: Text.Wrap
                    }
                    Label {
                        Layout.fillWidth: true
                        text: win.pageStatus === "checking" ? ""
                              : win.onOutput
                                ? (win.pageStatus === "ok"
                                   ? qsTr("Nothing on this computer stops you from hearing calls.")
                                   : qsTr("Fix the items below, then play the test sound again."))
                                : (win.pageStatus === "ok"
                                   ? qsTr("Nothing on this computer stops calls from hearing you.")
                                   : qsTr("Fix the items below, then rejoin the call or reload its page."))
                        color: win.mutedText
                        wrapMode: Text.Wrap
                    }
                }

                ActionButton {
                    visible: win.fixableCount > 0
                    primary: true
                    text: qsTr("Fix all")
                    onClicked: backend.fixAll(win.onOutput ? "output" : "input")
                }
            }

            // Default microphone and live level
            Rectangle {
                visible: !win.onOutput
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

                    // Always says what the test is doing, so a click never looks ignored.
                    Label {
                        Layout.fillWidth: true
                        text: meter.error !== "" ? meter.error
                              : meter.silent ? qsTr("No sound arrives from this microphone.")
                              : meter.heard ? qsTr("Sound is coming through.")
                              : meter.running ? qsTr("Listening… say something.")
                              : qsTr("Press Space and say something to check that sound comes through.")
                        color: meter.error !== "" || meter.silent ? win.errorColor
                               : meter.heard ? win.okColor : win.mutedText
                        font.pixelSize: 13
                        wrapMode: Text.Wrap
                    }
                }
            }

            // Default output and the speaker test
            Rectangle {
                visible: win.onOutput
                Layout.fillWidth: true
                Layout.preferredHeight: outColumn.implicitHeight + 32
                color: win.panel
                radius: theme.radius

                ColumnLayout {
                    id: outColumn
                    anchors.fill: parent
                    anchors.margins: 16
                    spacing: 12

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 12
                        Label {
                            text: qsTr("Output")
                            color: win.mutedText
                        }
                        ComboBox {
                            Layout.fillWidth: true
                            model: backend.sinks
                            textRole: "description"
                            valueRole: "name"
                            currentIndex: {
                                for (let i = 0; i < backend.sinks.length; ++i)
                                    if (backend.sinks[i].isDefault)
                                        return i
                                return -1
                            }
                            displayText: currentIndex < 0 ? qsTr("None") : currentText
                            onActivated: index => backend.setDefaultSink(backend.sinks[index].name)
                        }
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 12

                        // Which speaker should be sounding right now
                        Repeater {
                            model: speakerTest.stereo ? [["left", qsTr("Left")], ["right", qsTr("Right")]]
                                                      : [["left", qsTr("Mono")]]
                            Rectangle {
                                required property var modelData
                                readonly property bool active: speakerTest.running
                                    && (speakerTest.side === modelData[0] || !speakerTest.stereo)
                                Layout.fillWidth: true
                                Layout.preferredHeight: 28
                                radius: Math.min(6, theme.radius)
                                color: active ? Qt.alpha(theme.accent, 0.25) : "#26262b"
                                border.width: active ? 1 : 0
                                border.color: theme.accent
                                Behavior on color { ColorAnimation { duration: 120 } }
                                Label {
                                    anchors.centerIn: parent
                                    text: modelData[1]
                                    font.bold: parent.active
                                    color: parent.active ? "white" : win.mutedText
                                }
                            }
                        }

                        ActionButton {
                            primary: speakerTest.running
                            text: speakerTest.running ? qsTr("Stop") : qsTr("Play test sound")
                            onClicked: speakerTest.toggle()
                        }
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        visible: speakerTest.asking
                        spacing: 12
                        Label {
                            Layout.fillWidth: true
                            text: speakerTest.stereo
                                  ? qsTr("Did you hear the chime on both sides?")
                                  : qsTr("Did you hear the chime?")
                            font.bold: true
                            wrapMode: Text.Wrap
                        }
                        ActionButton { primary: true; text: qsTr("Yes (Y)"); onClicked: speakerTest.answer(true) }
                        ActionButton { text: qsTr("No (N)"); onClicked: speakerTest.answer(false) }
                    }

                    Label {
                        Layout.fillWidth: true
                        visible: !speakerTest.asking
                        text: speakerTest.error !== "" ? speakerTest.error
                              : speakerTest.running ? qsTr("Playing… listen for a chime.")
                              : speakerTest.result === "stalled" ? qsTr("The sound never left the computer.")
                              : speakerTest.result === "heard" ? qsTr("Sound is coming out.")
                              : speakerTest.result === "notHeard" ? qsTr("You didn't hear the test sound.")
                              : qsTr("Press Space to play a chime, first on the left, then on the right.")
                        color: speakerTest.error !== "" || speakerTest.result === "stalled"
                               || speakerTest.result === "notHeard" ? win.errorColor
                               : speakerTest.result === "heard" ? win.okColor : win.mutedText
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
                model: win.pageFindings
                boundsBehavior: Flickable.StopAtBounds
                ScrollBar.vertical: ScrollBar {}

                header: Item {
                    width: list.width
                    height: recorderColumn.visible ? recorderColumn.implicitHeight + 12 : 0
                    ColumnLayout {
                        id: recorderColumn
                        width: parent.width
                        visible: (win.onOutput ? backend.players : backend.recorders).length > 0
                        spacing: 4
                        Label {
                            text: win.onOutput ? qsTr("Playing now") : qsTr("Recording now")
                            color: win.mutedText
                            font.pixelSize: 13
                            font.bold: true
                        }
                        Repeater {
                            model: win.onOutput ? backend.players : backend.recorders
                            Label {
                                required property var modelData
                                Layout.fillWidth: true
                                elide: Text.ElideRight
                                text: modelData.sink !== undefined
                                      ? (modelData.paused ? qsTr("%1 to %2 (paused)") : qsTr("%1 to %2"))
                                            .arg(modelData.application).arg(modelData.sink)
                                      : (modelData.paused ? qsTr("%1 from %2 (paused)") : qsTr("%1 from %2"))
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
                            ["1  2", qsTr("Microphone or speakers")],
                            ["Y  N", qsTr("Answer whether you heard the chime")],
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
                            qsTr("Microphone or speakers"),
                            qsTr("Answer whether you heard the chime"),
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
