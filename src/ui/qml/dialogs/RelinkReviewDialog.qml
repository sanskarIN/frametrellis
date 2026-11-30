// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Dialogs
import QtQuick.Layouts
import FrameTrellis

FtDialog {
    id: dialog
    required property AppController app
    readonly property RelinkReviewController review: app.relinkReview
    readonly property var rows: review.entries
    readonly property var totals: review.summary
    readonly property int chosenCount: review.appliedCount
    readonly property bool hasData: review.hasReview
    property string selectedFolder: ""
    property string filterText: ""
    property bool includePaths: false
    property string resultFilter: "all"
    property string currentlyExpanded: ""
    property var selectedChoice: ({})
    property var inspectedChoice: ({})
    readonly property var filteredRows: {
        const results = []
        const value = filterText.trim().toLocaleLowerCase()
        for (let i = 0; i < rows.length; ++i) {
            const entry = rows[i]
            if (resultFilter === "missing" && entry.compatibleChoices > 0)
                continue
            if (resultFilter === "choices" && entry.compatibleChoices === 0)
                continue
            if (resultFilter === "ambiguous" && entry.state !== "ambiguous")
                continue
            if (resultFilter === "applied" && !entry.applied)
                continue
            if (value.length) {
                const text = String(entry.name || "").toLocaleLowerCase()
                const path = String(entry.missingPath || "").toLocaleLowerCase()
                if (text.indexOf(value) < 0 && path.indexOf(value) < 0)
                    continue
            }
            results.push(entry)
        }
        return results
    }

    title: qsTr("Guided media relink review")
    objectName: "relinkReviewDialog"
    implicitWidth: 940
    height: Math.min(parent ? parent.height - 24 : 750, 750)
    closePolicy: Popup.CloseOnEscape

    function presentChoice(assetId, candidate) {
        if (dialog.review.busy)
            return
        selectedChoice = { assetId: assetId, path: candidate.path,
                           filename: candidate.filename, score: candidate.score }
        inspectedChoice = dialog.review.inspectCandidate(assetId, candidate.path)
        confirmChoice.open()
    }

    function beginScan() {
        if (dialog.review.busy)
            return
        if (!selectedFolder.length) {
            chooseFolder.open()
            return
        }
        currentlyExpanded = ""
        filterText = ""
        resultFilter = "all"
        dialog.review.scanFolder(selectedFolder)
    }

    onOpened: {
        app.playback.pause()
        if (!selectedFolder.length) {
            const projectFolder = app.project.projectFolder()
            if (projectFolder.length)
                selectedFolder = projectFolder
        }
    }

    Connections {
        target: dialog.app.project
        function onDocumentReplaced() {
            if (dialog.visible)
                dialog.close()
        }
    }

    FolderDialog {
        id: chooseFolder
        title: qsTr("Choose a search folder for missing source media")
        currentFolder: dialog.app.fileUrl(
                           dialog.selectedFolder.length ? dialog.selectedFolder
                                                        : dialog.app.project.projectFolder())
        onAccepted: {
            dialog.selectedFolder = dialog.app.localPath(selectedFolder)
            dialog.beginScan()
        }
    }

    FileDialog {
        id: exportJsonDialog
        title: qsTr("Export relink review as JSON")
        fileMode: FileDialog.SaveFile
        nameFilters: [qsTr("JSON files (*.json)")]
        defaultSuffix: "json"
        currentFolder: dialog.app.fileUrl(dialog.app.project.projectFolder())
        onAccepted: dialog.review.exportJson(dialog.app.localPath(selectedFile),
                                              dialog.includePaths)
    }

    FileDialog {
        id: exportCsvDialog
        title: qsTr("Export relink review as CSV")
        fileMode: FileDialog.SaveFile
        nameFilters: [qsTr("CSV files (*.csv)")]
        defaultSuffix: "csv"
        currentFolder: dialog.app.fileUrl(dialog.app.project.projectFolder())
        onAccepted: dialog.review.exportCsv(dialog.app.localPath(selectedFile),
                                             dialog.includePaths)
    }

    Dialog {
        id: confirmChoice
        modal: true
        anchors.centerIn: Overlay.overlay
        title: qsTr("Confirm replacement media")
        standardButtons: Dialog.Ok | Dialog.Cancel
        width: Math.min(540, parent ? parent.width - 30 : 540)
        property bool canAccept: !!(dialog.inspectedChoice.ready)
        onAccepted: {
            if (!canAccept)
                return
            dialog.review.relinkCandidate(dialog.selectedChoice.assetId,
                                           dialog.selectedChoice.path)
        }
        contentItem: ColumnLayout {
            spacing: Theme.spacingM

            Label {
                Layout.fillWidth: true
                text: qsTr("Relink %1?").arg(dialog.selectedChoice.filename || "")
                color: Theme.text
                wrapMode: Text.WordWrap
                font.weight: Font.DemiBold
            }
            Text {
                Layout.fillWidth: true
                text: qsTr("This changes the project reference, not the file on disk. The change can be undone.")
                color: Theme.textMuted
                wrapMode: Text.WordWrap
                textFormat: Text.PlainText
            }
            Text {
                Layout.fillWidth: true
                text: dialog.selectedChoice.path || ""
                color: Theme.textMuted
                wrapMode: Text.WrapAnywhere
                font.pixelSize: Theme.fontSizeSmall
                textFormat: Text.PlainText
            }
            Text {
                Layout.fillWidth: true
                visible: !!dialog.inspectedChoice.error
                text: dialog.inspectedChoice.error || ""
                color: Theme.danger
                wrapMode: Text.WordWrap
                textFormat: Text.PlainText
            }
            Text {
                Layout.fillWidth: true
                text: qsTr("Compatibility: %1")
                    .arg(dialog.inspectedChoice.ready ? qsTr("validated")
                                                    : qsTr("cannot relink"))
                color: dialog.inspectedChoice.ready ? Theme.text : Theme.danger
            }
            Repeater {
                model: dialog.inspectedChoice.warnings || []
                delegate: Text {
                    required property string modelData
                    Layout.fillWidth: true
                    text: "• " + modelData
                    color: Theme.warning
                    wrapMode: Text.WordWrap
                    textFormat: Text.PlainText
                }
            }
        }
    }

    contentItem: ColumnLayout {
        spacing: Theme.spacingM

        Text {
            Layout.fillWidth: true
            text: qsTr("Review candidate files before changing missing references. Nothing is relinked automatically. Scanning and reports never modify original source media.")
            color: Theme.textMuted
            wrapMode: Text.WordWrap
            textFormat: Text.PlainText
            font.pixelSize: Theme.fontSize
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.spacingS
            Label {
                text: qsTr("Search folder")
                color: Theme.textMuted
            }
            TextField {
                id: folderField
                objectName: "relinkReviewFolder"
                Layout.fillWidth: true
                readOnly: true
                text: dialog.selectedFolder
                placeholderText: qsTr("Choose a media folder")
                Accessible.name: qsTr("Folder scanned for missing media")
            }
            FtButton {
                text: qsTr("Browse…")
                enabled: !dialog.review.busy
                onClicked: chooseFolder.open()
            }
            FtButton {
                text: qsTr("Rescan")
                enabled: !dialog.review.busy && dialog.selectedFolder.length > 0
                onClicked: dialog.beginScan()
            }
            FtButton {
                text: qsTr("Cancel")
                visible: dialog.review.busy
                onClicked: dialog.review.cancel()
            }
        }

        RowLayout {
            Layout.fillWidth: true
            visible: dialog.review.busy
            spacing: Theme.spacingS
            BusyIndicator {
                running: dialog.review.busy
                implicitWidth: 25
                implicitHeight: 25
            }
            Text {
                Layout.fillWidth: true
                text: dialog.review.status
                color: Theme.textMuted
                wrapMode: Text.WordWrap
            }
        }

        Rectangle {
            Layout.fillWidth: true
            color: Theme.panelAlt
            border.color: dialog.review.error.length ? Theme.danger : Theme.border
            radius: Theme.radius
            implicitHeight: contentMessage.implicitHeight + 18
            visible: dialog.review.error.length > 0 || dialog.review.status.length > 0

            Text {
                id: contentMessage
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                anchors.margins: 9
                text: dialog.review.error.length ? dialog.review.error : dialog.review.status
                color: dialog.review.error.length ? Theme.danger : Theme.textMuted
                wrapMode: Text.WordWrap
                textFormat: Text.PlainText
            }
        }

        GridLayout {
            Layout.fillWidth: true
            visible: dialog.hasData
            columns: 4
            columnSpacing: Theme.spacingS
            rowSpacing: Theme.spacingS

            Repeater {
                model: [
                    { title: qsTr("Missing sources"),
                      value: dialog.totals.missingAssets || 0 },
                    { title: qsTr("Candidates"),
                      value: dialog.totals.compatibleChoices || 0 },
                    { title: qsTr("Uniquely matched"),
                      value: dialog.totals.uniquelyMatched || 0 },
                    { title: qsTr("Relinked"),
                      value: dialog.review.appliedCount }
                ]
                delegate: Rectangle {
                    required property var modelData
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    implicitHeight: 65
                    color: Theme.panelAlt
                    radius: Theme.radius
                    border.color: Theme.border
                    ColumnLayout {
                        anchors.fill: parent
                        anchors.margins: Theme.spacingS
                        spacing: 1
                        Text {
                            Layout.fillWidth: true
                            text: String(modelData.value)
                            color: Theme.text
                            font.bold: true
                            font.pixelSize: Theme.fontSizeLarge
                        }
                        Text {
                            Layout.fillWidth: true
                            text: modelData.title
                            color: Theme.textMuted
                            elide: Text.ElideRight
                            font.pixelSize: Theme.fontSizeSmall
                        }
                    }
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            visible: dialog.hasData
            spacing: Theme.spacingS

            TextField {
                Layout.fillWidth: true
                placeholderText: qsTr("Filter by source name or path")
                text: dialog.filterText
                onTextChanged: dialog.filterText = text
                Accessible.name: qsTr("Filter missing media results")
            }
            ComboBox {
                id: stateFilter
                objectName: "relinkReviewFilter"
                implicitWidth: 180
                model: [
                    qsTr("All sources"),
                    qsTr("Have choices"),
                    qsTr("No compatible files"),
                    qsTr("Ambiguous matches"),
                    qsTr("Already relinked")
                ]
                onCurrentIndexChanged: {
                    const filters = ["all", "choices", "missing", "ambiguous", "applied"]
                    dialog.resultFilter = filters[Math.max(0, currentIndex)]
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            visible: dialog.hasData

            Text {
                Layout.fillWidth: true
                color: Theme.textMuted
                text: qsTr("%1 of %2 source(s) shown · %3 files scanned · %4 probed")
                    .arg(dialog.filteredRows.length)
                    .arg(dialog.rows.length)
                    .arg(dialog.totals.scannedFiles || 0)
                    .arg(dialog.totals.probedFiles || 0)
                font.pixelSize: Theme.fontSizeSmall
                elide: Text.ElideRight
            }
            Text {
                visible: !!dialog.totals.truncated
                text: qsTr("Incomplete scan")
                color: Theme.warning
                font.bold: true
            }
            FtButton {
                text: qsTr("Apply unique matches")
                enabled: dialog.review.remainingCount > 0
                         && !dialog.review.busy && !dialog.totals.truncated
                onClicked: dialog.review.applyUniqueCandidates()
            }
        }

        ListView {
            id: resultsList
            objectName: "relinkReviewResults"
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            visible: dialog.hasData
            model: dialog.filteredRows
            spacing: Theme.spacingS
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: ScrollBar {
                policy: ScrollBar.AsNeeded
            }

            delegate: Rectangle {
                id: entryCard
                required property var modelData
                readonly property bool expanded:
                    dialog.currentlyExpanded === modelData.assetId
                width: ListView.view ? ListView.view.width - 10 : 850
                implicitHeight: details.implicitHeight + 18
                height: implicitHeight
                color: Theme.panelAlt
                border.color: modelData.applied ? Theme.accent : Theme.border
                border.width: 1
                radius: Theme.radius

                ColumnLayout {
                    id: details
                    x: 10
                    y: 9
                    width: parent.width - 20
                    spacing: Theme.spacingS

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: Theme.spacingS
                        Text {
                            Layout.fillWidth: true
                            text: entryCard.modelData.name
                            color: Theme.text
                            font.bold: true
                            elide: Text.ElideRight
                            textFormat: Text.PlainText
                        }
                        Text {
                            text: entryCard.modelData.applied ? qsTr("Relinked")
                                  : entryCard.modelData.state
                            color: entryCard.modelData.applied ? Theme.accent
                                   : entryCard.modelData.state === "ambiguous"
                                     ? Theme.warning : Theme.textMuted
                            font.pixelSize: Theme.fontSizeSmall
                        }
                        FtButton {
                            text: entryCard.expanded ? qsTr("Hide choices")
                                                      : qsTr("Show choices")
                            enabled: (entryCard.modelData.candidates || []).length > 0
                            onClicked: dialog.currentlyExpanded =
                                entryCard.expanded ? "" : entryCard.modelData.assetId
                        }
                    }

                    Text {
                        Layout.fillWidth: true
                        text: qsTr("%1 · %2 clip uses · %3 compatible choice(s)")
                            .arg(entryCard.modelData.kind)
                            .arg(entryCard.modelData.clipUses || 0)
                            .arg(entryCard.modelData.compatibleChoices || 0)
                        color: Theme.textMuted
                        font.pixelSize: Theme.fontSizeSmall
                        wrapMode: Text.WordWrap
                    }

                    Text {
                        Layout.fillWidth: true
                        text: entryCard.modelData.missingPath || ""
                        color: Theme.textFaint
                        font.pixelSize: Theme.fontSizeSmall
                        wrapMode: Text.WrapAnywhere
                        textFormat: Text.PlainText
                    }

                    Text {
                        Layout.fillWidth: true
                        text: entryCard.modelData.message || ""
                        color: Theme.textMuted
                        font.pixelSize: Theme.fontSizeSmall
                        wrapMode: Text.WordWrap
                        textFormat: Text.PlainText
                    }

                    ColumnLayout {
                        Layout.fillWidth: true
                        visible: entryCard.expanded
                        spacing: Theme.spacingS

                        Repeater {
                            model: entryCard.modelData.candidates || []
                            delegate: Rectangle {
                                id: candidateCard
                                required property var modelData
                                Layout.fillWidth: true
                                Layout.minimumWidth: 0
                                implicitHeight: candidateContent.implicitHeight + 16
                                color: Theme.raised
                                border.color: modelData.compatible
                                              ? Theme.borderStrong : Theme.danger
                                radius: Theme.radius

                                ColumnLayout {
                                    id: candidateContent
                                    x: 8
                                    y: 8
                                    width: parent.width - 16
                                    spacing: 4

                                    RowLayout {
                                        Layout.fillWidth: true
                                        Text {
                                            Layout.fillWidth: true
                                            text: candidateCard.modelData.filename
                                            color: Theme.text
                                            font.weight: Font.DemiBold
                                            elide: Text.ElideRight
                                            textFormat: Text.PlainText
                                        }
                                        Text {
                                            text: qsTr("Score: %1")
                                                .arg(candidateCard.modelData.score || 0)
                                            color: Theme.textMuted
                                            font.pixelSize: Theme.fontSizeSmall
                                        }
                                        FtButton {
                                            text: qsTr("Relink")
                                            enabled: !!candidateCard.modelData.compatible
                                                     && !!entryCard.modelData.stillMissing
                                                     && !dialog.review.busy
                                            onClicked: dialog.presentChoice(
                                                entryCard.modelData.assetId,
                                                candidateCard.modelData)
                                        }
                                    }
                                    Text {
                                        Layout.fillWidth: true
                                        text: candidateCard.modelData.path
                                        color: Theme.textFaint
                                        wrapMode: Text.WrapAnywhere
                                        font.pixelSize: Theme.fontSizeSmall
                                        textFormat: Text.PlainText
                                    }
                                    Text {
                                        Layout.fillWidth: true
                                        visible: !!candidateCard.modelData.evidence
                                                 && candidateCard.modelData.evidence.length > 0
                                        text: qsTr("Evidence: %1").arg(
                                                  (candidateCard.modelData.evidence || [])
                                                  .join(" · "))
                                        color: Theme.textMuted
                                        wrapMode: Text.WordWrap
                                        font.pixelSize: Theme.fontSizeSmall
                                        textFormat: Text.PlainText
                                    }
                                    Repeater {
                                        model: candidateCard.modelData.warnings || []
                                        delegate: Text {
                                            required property string modelData
                                            Layout.fillWidth: true
                                            text: "• " + modelData
                                            color: Theme.warning
                                            wrapMode: Text.WordWrap
                                            font.pixelSize: Theme.fontSizeSmall
                                            textFormat: Text.PlainText
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }

            Text {
                anchors.centerIn: parent
                visible: dialog.filteredRows.length === 0
                text: qsTr("No sources match the current filter.")
                color: Theme.textMuted
            }
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.fillHeight: true
            visible: !dialog.hasData && !dialog.review.busy
            color: Theme.panelAlt
            border.color: Theme.border
            radius: Theme.radius

            ColumnLayout {
                anchors.centerIn: parent
                width: Math.min(parent.width - 40, 520)
                spacing: Theme.spacingM
                Text {
                    Layout.fillWidth: true
                    text: qsTr("Find missing media without guessing")
                    color: Theme.text
                    font.pixelSize: Theme.fontSizeLarge
                    font.bold: true
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.WordWrap
                }
                Text {
                    Layout.fillWidth: true
                    text: qsTr("Choose a folder and scan. The review checks names, file sizes, timestamps, media types and timeline compatibility. You can inspect every candidate before editing.")
                    color: Theme.textMuted
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.WordWrap
                }
                FtButton {
                    Layout.alignment: Qt.AlignHCenter
                    text: qsTr("Choose a folder")
                    onClicked: chooseFolder.open()
                }
            }
        }

        Rectangle {
            Layout.fillWidth: true
            visible: dialog.hasData
            color: Theme.panelAlt
            border.color: Theme.border
            radius: Theme.radius
            implicitHeight: exportRow.implicitHeight + 16

            RowLayout {
                id: exportRow
                x: 8
                y: 8
                width: parent.width - 16
                spacing: Theme.spacingS
                CheckBox {
                    id: includePathsCheck
                    checked: false
                    text: qsTr("Include local source paths in exported reports")
                    onToggled: dialog.includePaths = checked
                }
                Item { Layout.fillWidth: true }
                FtButton {
                    text: qsTr("Copy summary")
                    onClicked: dialog.review.copySummary()
                }
                FtButton {
                    text: qsTr("Export JSON…")
                    onClicked: exportJsonDialog.open()
                }
                FtButton {
                    text: qsTr("Export CSV…")
                    onClicked: exportCsvDialog.open()
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.spacingS
            Text {
                Layout.fillWidth: true
                text: qsTr("No source files are copied, moved or deleted. Each relink is one Undo step.")
                color: Theme.textFaint
                wrapMode: Text.WordWrap
                font.pixelSize: Theme.fontSizeSmall
            }
            FtButton {
                text: qsTr("Close")
                onClicked: dialog.close()
            }
        }
    }
}
