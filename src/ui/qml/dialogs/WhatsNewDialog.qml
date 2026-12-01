// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 Sanskar and FrameTrellis contributors
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import FrameTrellis

// Completely offline, read-only release highlights. Do not list features that
// are still in development branches or require a network request to render.
FtDialog {
    id: dialog
    required property AppController app
    title: qsTr("What's New in FrameTrellis 1.6.0")
    implicitWidth: 700
    closePolicy: Popup.CloseOnEscape
    onClosed: app.markWhatsNewSeen()

    readonly property var highlights: [
        {
            number: "01",
            title: qsTr("Timeline review and reports"),
            body: qsTr("Find picture and audio coverage gaps, inspect missing or changed media, and navigate directly to review findings. Export read-only JSON or offline HTML reports.")
        },
        {
            number: "02",
            title: qsTr("Project checkpoints"),
            body: qsTr("Create labelled local snapshots, compare project edits, and restore a checkpoint as unsaved work. Your existing project file and source media remain untouched.")
        },
        {
            number: "03",
            title: qsTr("Portable project bundles"),
            body: qsTr("Make a new project folder containing all imported media or only timeline-used media. Reopen it elsewhere and verify copied files using SHA-256 checksums.")
        }
    ]

    contentItem: ScrollView {
        id: scroll
        implicitHeight: 444
        clip: true
        ScrollBar.horizontal.policy: ScrollBar.AlwaysOff

        ColumnLayout {
            width: scroll.availableWidth
            spacing: Theme.spacingM

            RowLayout {
                Layout.fillWidth: true
                spacing: Theme.spacingL

                Rectangle {
                    Layout.preferredWidth: 80
                    Layout.preferredHeight: 76
                    radius: Theme.radius + 2
                    color: Theme.raised
                    border.color: Theme.accent
                    Text {
                        anchors.centerIn: parent
                        text: "1.6"
                        color: Theme.accent
                        font.pixelSize: 28
                        font.weight: Font.Bold
                        Accessible.name: qsTr("Version 1.6")
                    }
                }
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: Theme.spacingXs
                    Text {
                        Layout.fillWidth: true
                        text: qsTr("New ways to protect, review and move your edits")
                        color: Theme.text
                        wrapMode: Text.WordWrap
                        font.pixelSize: Theme.fontSizeLarge
                        font.weight: Font.DemiBold
                    }
                    Text {
                        Layout.fillWidth: true
                        text: qsTr("Three editing workflows, available locally without an account.")
                        color: Theme.textMuted
                        wrapMode: Text.WordWrap
                        font.pixelSize: Theme.fontSize
                    }
                }
            }

            Repeater {
                model: dialog.highlights
                delegate: Rectangle {
                    required property var modelData
                    required property int index
                    Layout.fillWidth: true
                    implicitHeight: featureContent.implicitHeight + Theme.spacingL * 2
                    radius: Theme.radius
                    color: Theme.panelAlt
                    border.color: Theme.border

                    RowLayout {
                        id: featureContent
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.margins: Theme.spacingL
                        spacing: Theme.spacingM

                        Text {
                            Layout.alignment: Qt.AlignTop
                            text: modelData.number
                            color: Theme.accent
                            font.pixelSize: Theme.fontSizeLarge
                            font.weight: Font.Bold
                            font.family: Theme.monoFamily
                        }
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: Theme.spacingXs
                            Text {
                                objectName: "whatsNewFeatureTitle" + (index + 1)
                                Layout.fillWidth: true
                                text: modelData.title
                                color: Theme.text
                                font.pixelSize: Theme.fontSizeLarge
                                font.weight: Font.DemiBold
                                wrapMode: Text.WordWrap
                            }
                            Text {
                                Layout.fillWidth: true
                                text: modelData.body
                                color: Theme.textMuted
                                font.pixelSize: Theme.fontSize
                                wrapMode: Text.WordWrap
                            }
                        }
                    }
                }
            }

            Rectangle {
                Layout.fillWidth: true
                implicitHeight: compatibilityText.implicitHeight + Theme.spacingM * 2
                radius: Theme.radius
                color: Theme.raised
                border.color: Theme.border
                Text {
                    id: compatibilityText
                    objectName: "whatsNewCompatibilityNote"
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: parent.top
                    anchors.margins: Theme.spacingM
                    text: qsTr("Before upgrading older projects: the new project format may not open in previous versions. Keep a separate copy. Checkpoints do not back up source media; bundles are editable projects, not exported videos.")
                    color: Theme.textMuted
                    font.pixelSize: Theme.fontSizeSmall
                    wrapMode: Text.WordWrap
                }
            }

            Text {
                Layout.fillWidth: true
                text: qsTr("Windows x64 downloads are available; Linux and macOS can be built from source. Experimental packages are not official installers.")
                color: Theme.textFaint
                font.pixelSize: Theme.fontSizeSmall
                wrapMode: Text.WordWrap
            }
        }
    }

    footer: DialogButtons {
        FtButton {
            text: qsTr("Full release notes")
            onClicked: dialog.app.openUrl("https://github.com/sanskarIN/frametrellis/blob/main/docs/releases/v1.6.0.md")
        }
        Item { Layout.fillWidth: true }
        FtButton {
            objectName: "whatsNewContinueButton"
            text: qsTr("Continue editing")
            primary: true
            onClicked: dialog.close()
        }
    }
}
