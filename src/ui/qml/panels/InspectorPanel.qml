// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 Sanskar and FrameTrellis contributors
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import FrameTrellis

// Properties of the selected clip or transition, or an overview of the project when nothing is
// selected.
PanelFrame {
    id: panel

    required property AppController app
    readonly property var clip: app.timeline.selectedClip
    readonly property bool hasClip: clip.count === 1
    readonly property var transition: app.timeline.selectedTransition
    readonly property bool hasTransition: transition.count === 1
    readonly property real fps: Math.max(1, app.timeline.frameRate)
    readonly property var automation: app.timeline.audioAutomation
    readonly property var opacityAutomation: app.timeline.opacityAutomation
    readonly property var transformAutomation: app.timeline.transformAutomation

    title: hasClip ? qsTr("Clip") : (hasTransition ? qsTr("Transition") : qsTr("Project"))

    function setProp(name, value) {
        app.timeline.setClipProperty(clip.clipId, name, value)
    }

    component CopyPreviousPointControl: ColumnLayout {
        id: copyControl

        required property string buttonName
        required property string actionName
        required property var automation
        required property bool trackLocked
        signal copyRequested()

        Layout.fillWidth: true
        spacing: 2

        readonly property bool canCopy: automation.canCopyPrevious || false
        readonly property string copyDescription: qsTr("Copy values from the previous point in this trim. The playhead must be on an empty frame.")
        readonly property string unavailableReason: {
            if (trackLocked)
                return qsTr("Unlock the track to copy a point.")
            if (!(automation.available || false))
                return qsTr("Keyframe editing is unavailable for this clip.")
            if (!(automation.canEdit || false))
                return qsTr("Pause with the playhead inside this clip to copy a point.")
            if (automation.atKeyframe || false)
                return qsTr("The playhead is already on a point.")
            if (!(automation.hasPrevious || false))
                return qsTr("No earlier point in this trim.")
            return qsTr("Unable to copy a point at this playhead.")
        }

        FtButton {
            objectName: copyControl.buttonName
            text: qsTr("Copy previous point")
            Layout.fillWidth: true
            enabled: copyControl.canCopy
            hoverEnabled: true
            Accessible.name: copyControl.actionName
            Accessible.description: copyControl.canCopy ? copyControl.copyDescription : copyControl.unavailableReason
            ToolTip.visible: hovered && enabled
            ToolTip.text: copyControl.copyDescription
            onClicked: copyControl.copyRequested()
        }
        Text {
            visible: !copyControl.canCopy
            text: copyControl.unavailableReason
            color: Theme.textMuted
            font.pixelSize: Theme.fontSizeSmall
            wrapMode: Text.WordWrap
            Layout.fillWidth: true
        }
    }

    ScrollView {
        id: scroll
        objectName: "inspectorScroll"
        anchors.fill: parent
        anchors.margins: Theme.spacingM
        contentWidth: availableWidth
        clip: true

        ColumnLayout {
            width: scroll.availableWidth
            spacing: Theme.spacingM

            // ---- Project overview ----
            ColumnLayout {
                visible: !panel.hasClip && !panel.hasTransition
                Layout.fillWidth: true
                spacing: Theme.spacingS
                Text {
                    text: panel.app.project.name
                    color: Theme.text
                    font.pixelSize: Theme.fontSizeLarge
                    font.weight: Font.DemiBold
                    elide: Text.ElideRight
                    Layout.fillWidth: true
                }
                Text {
                    text: panel.app.project.settingsSummary
                    color: Theme.textMuted
                    font.pixelSize: Theme.fontSize
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }
                Text {
                    text: qsTr("Length: %1").arg(panel.app.timeline.clock(panel.app.timeline.duration))
                    color: Theme.textMuted
                    font.pixelSize: Theme.fontSize
                }
                Text {
                    text: panel.app.project.hasFilePath ? panel.app.project.filePath : qsTr("Not saved yet")
                    color: Theme.textFaint
                    font.pixelSize: Theme.fontSizeSmall
                    wrapMode: Text.WrapAnywhere
                    Layout.fillWidth: true
                }
                Rectangle { Layout.fillWidth: true; height: 1; color: Theme.border; Layout.topMargin: Theme.spacingS }
                Text {
                    text: panel.clip.count > 1 ? qsTr("%1 clips selected").arg(panel.clip.count)
                                               : qsTr("Select a clip on the timeline to adjust its volume, fades and picture, or a transition to change its length.")
                    color: Theme.textMuted
                    font.pixelSize: Theme.fontSize
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }
            }

            // ---- Transition ----
            ColumnLayout {
                objectName: "transitionInspector"
                visible: panel.hasTransition
                enabled: !(panel.transition.locked || false)
                Layout.fillWidth: true
                spacing: Theme.spacingS
                Text {
                    text: panel.transition.kind || ""
                    color: Theme.text
                    font.pixelSize: Theme.fontSizeLarge
                    font.weight: Font.DemiBold
                    Layout.fillWidth: true
                }
                Text {
                    text: qsTr("From “%1” to “%2” on %3, centred on the cut at %4.")
                              .arg(panel.transition.fromName || "").arg(panel.transition.toName || "")
                              .arg(panel.transition.trackName || "").arg(panel.transition.cutText || "")
                    color: Theme.textMuted
                    font.pixelSize: Theme.fontSizeSmall
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }
                ValueSlider {
                    objectName: "transitionLength"
                    label: qsTr("Length")
                    from: panel.transition.minDuration || 2
                    to: Math.max(from + 1, panel.transition.maxDuration || 2)
                    stepSize: 1
                    defaultValue: Math.min(to, panel.fps)
                    value: panel.transition.duration || 2
                    format: v => (v / panel.fps).toFixed(2) + " s"
                    onMoved: v => panel.app.timeline.setTransitionDuration(panel.transition.transitionId, Math.round(v))
                    onCommitted: panel.app.timeline.endEdit()
                }
                Text {
                    text: qsTr("The longest possible transition is %1 s; it is limited by the length of the clips and the media available beyond the cut.")
                              .arg(((panel.transition.maxDuration || 0) / panel.fps).toFixed(2))
                    color: Theme.textFaint
                    font.pixelSize: Theme.fontSizeSmall
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }
                FtButton {
                    text: qsTr("Remove transition")
                    iconName: "trash"
                    destructive: true
                    onClicked: panel.app.timeline.removeTransition(panel.transition.transitionId)
                }
            }

            // ---- Clip details ----
            ColumnLayout {
                visible: panel.hasClip
                Layout.fillWidth: true
                spacing: 4
                Text {
                    text: panel.clip.name || ""
                    color: Theme.text
                    font.pixelSize: Theme.fontSizeLarge
                    font.weight: Font.DemiBold
                    elide: Text.ElideMiddle
                    Layout.fillWidth: true
                }
                Text {
                    text: (panel.clip.details || "") + (panel.clip.offline ? "  ·  " + qsTr("offline") : "")
                    color: panel.clip.offline ? Theme.danger : Theme.textMuted
                    font.pixelSize: Theme.fontSizeSmall
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }
                GridLayout {
                    columns: 2
                    columnSpacing: Theme.spacingM
                    rowSpacing: 2
                    Layout.topMargin: Theme.spacingXs
                    Repeater {
                        model: [
                            [qsTr("Track"), panel.clip.trackName + (panel.clip.locked ? qsTr(" (locked)") : "")],
                            [qsTr("Start"), panel.clip.startText],
                            [qsTr("End"), panel.clip.endText],
                            [qsTr("Duration"), panel.clip.durationText],
                            [qsTr("Source in"), panel.clip.sourceInText],
                            [qsTr("Source out"), panel.clip.sourceOutText]
                        ]
                        delegate: RowLayout {
                            required property var modelData
                            Layout.columnSpan: 2
                            Text { text: modelData[0]; color: Theme.textFaint; font.pixelSize: Theme.fontSizeSmall; Layout.preferredWidth: 72 }
                            Text { text: modelData[1] || ""; color: Theme.text; font.pixelSize: Theme.fontSizeSmall; font.family: Theme.monoFamily }
                        }
                    }
                }
            }

            // ---- Source slip ----
            ColumnLayout {
                objectName: "clipSlipControls"
                visible: panel.hasClip && panel.clip.kind !== "image"
                enabled: !panel.clip.locked
                Layout.fillWidth: true
                spacing: Theme.spacingS
                Rectangle { Layout.fillWidth: true; height: 1; color: Theme.border }
                Text {
                    text: qsTr("Slip Source")
                    color: Theme.text
                    font.weight: Font.DemiBold
                    font.pixelSize: Theme.fontSize
                }
                Text {
                    text: qsTr("Change which frames play without moving the clip or changing its duration.")
                    color: Theme.textMuted
                    font.pixelSize: Theme.fontSizeSmall
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: Theme.spacingS
                    FtButton {
                        text: qsTr("Earlier 1 frame")
                        enabled: panel.clip.sourceIn > 0
                        Layout.fillWidth: true
                        onClicked: panel.app.timeline.slipSelection(-1)
                    }
                    FtButton {
                        text: qsTr("Later 1 frame")
                        enabled: panel.clip.sourceLength > panel.clip.sourceIn + panel.clip.duration
                        Layout.fillWidth: true
                        onClicked: panel.app.timeline.slipSelection(1)
                    }
                }
            }

            // ---- Roll cut after this clip ----
            ColumnLayout {
                objectName: "clipRollControls"
                visible: panel.hasClip && (panel.clip.rollCutAvailable || false)
                enabled: !panel.clip.locked
                Layout.fillWidth: true
                spacing: Theme.spacingS
                Rectangle { Layout.fillWidth: true; height: 1; color: Theme.border }
                Text {
                    text: qsTr("Roll Following Cut")
                    color: Theme.text
                    font.weight: Font.DemiBold
                    font.pixelSize: Theme.fontSize
                }
                Text {
                    text: qsTr("Move this cut while keeping both clips' combined duration fixed. Source handles and transitions must remain valid.")
                    color: Theme.textMuted
                    font.pixelSize: Theme.fontSizeSmall
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: Theme.spacingS
                    FtButton {
                        text: qsTr("Earlier 1 frame")
                        Layout.fillWidth: true
                        onClicked: panel.app.timeline.rollSelection(-1)
                    }
                    FtButton {
                        text: qsTr("Later 1 frame")
                        Layout.fillWidth: true
                        onClicked: panel.app.timeline.rollSelection(1)
                    }
                }
            }

            // ---- Transition after this clip ----
            ColumnLayout {
                visible: panel.hasClip
                enabled: !panel.clip.locked
                Layout.fillWidth: true
                spacing: Theme.spacingS
                FtButton {
                    text: qsTr("Add transition to next clip")
                    iconName: "transition"
                    onClicked: panel.app.timeline.addTransition(panel.clip.clipId)
                }
            }

            // ---- Audio ----
            ColumnLayout {
                visible: panel.hasClip && panel.clip.hasAudio
                enabled: !panel.clip.locked
                Layout.fillWidth: true
                spacing: Theme.spacingS
                Rectangle { Layout.fillWidth: true; height: 1; color: Theme.border }
                RowLayout {
                    Layout.fillWidth: true
                    Text { text: qsTr("Audio"); color: Theme.text; font.weight: Font.DemiBold; font.pixelSize: Theme.fontSize; Layout.fillWidth: true }
                    FtCheckBox {
                        text: qsTr("Mute")
                        checked: panel.clip.muted || false
                        onToggled: { panel.setProp("muted", checked); panel.app.timeline.endEdit() }
                    }
                }
                ValueSlider {
                    label: qsTr("Volume")
                    from: 0; to: 4; stepSize: 0.01; defaultValue: 1
                    value: panel.clip.gain || 0
                    format: v => v <= 0 ? "−∞ dB" : ((20 * Math.log(v) / Math.LN10 >= 0 ? "+" : "") + (20 * Math.log(v) / Math.LN10).toFixed(1) + " dB")
                    onMoved: v => panel.setProp("gain", v)
                    onCommitted: panel.app.timeline.endEdit()
                }
                ValueSlider {
                    objectName: "clipStereoBalance"
                    visible: panel.clip.balanceAvailable || false
                    label: qsTr("Stereo Balance")
                    from: -1; to: 1; stepSize: 0.01; defaultValue: 0
                    value: panel.clip.balance || 0
                    format: v => Math.abs(v) < 0.005 ? qsTr("Centre")
                              : (Math.round(Math.abs(v) * 100) + (v < 0 ? qsTr("% Left") : qsTr("% Right")))
                    onMoved: v => panel.setProp("balance", v)
                    onCommitted: panel.app.timeline.endEdit()
                }
            }

            // ---- Volume automation ----
            ColumnLayout {
                objectName: "audioKeyframeControls"
                visible: panel.hasClip && panel.clip.hasAudio
                enabled: !panel.clip.locked && (panel.automation.available || false)
                Layout.fillWidth: true
                spacing: Theme.spacingS
                Rectangle { Layout.fillWidth: true; height: 1; color: Theme.border }
                Text {
                    text: qsTr("Volume Keyframes")
                    color: Theme.text
                    font.weight: Font.DemiBold
                    font.pixelSize: Theme.fontSize
                }
                Text {
                    text: qsTr("%1 points (%2 within this trim). Levels blend in dB and combine with Volume and fades.")
                              .arg(panel.automation.count || 0).arg(panel.automation.visibleCount || 0)
                    color: Theme.textMuted
                    font.pixelSize: Theme.fontSizeSmall
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }
                Text {
                    visible: !(panel.automation.canEdit || false)
                    text: qsTr("Pause with the playhead inside this clip to edit a point.")
                    color: Theme.textFaint
                    font.pixelSize: Theme.fontSizeSmall
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }
                ValueSlider {
                    objectName: "audioKeyframeLevel"
                    label: qsTr("Keyframe level")
                    from: -60; to: 12; stepSize: 0.1; defaultValue: 0
                    value: panel.automation.decibels || 0
                    enabled: (panel.automation.canEdit || false) && (panel.automation.atKeyframe || false)
                    format: v => (v >= 0 ? "+" : "") + v.toFixed(1) + " dB"
                    onMoved: v => panel.app.timeline.setAudioKeyframeAtPlayhead(v)
                    onCommitted: panel.app.timeline.endEdit()
                }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: Theme.spacingS
                    FtButton {
                        objectName: "addAudioKeyframe"
                        text: qsTr("Add point")
                        Layout.fillWidth: true
                        enabled: (panel.automation.canEdit || false) && !(panel.automation.atKeyframe || false)
                        onClicked: {
                            panel.app.timeline.endEdit()
                            panel.app.timeline.setAudioKeyframeAtPlayhead(panel.automation.decibels || 0)
                            panel.app.timeline.endEdit()
                        }
                    }
                    FtButton {
                        objectName: "removeAudioKeyframe"
                        text: qsTr("Remove point")
                        Layout.fillWidth: true
                        enabled: (panel.automation.canEdit || false) && (panel.automation.atKeyframe || false)
                        onClicked: panel.app.timeline.removeAudioKeyframeAtPlayhead()
                    }
                }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: Theme.spacingS
                    FtButton {
                        objectName: "previousAudioKeyframe"
                        text: qsTr("Previous point")
                        Layout.fillWidth: true
                        enabled: panel.automation.hasPrevious || false
                        onClicked: panel.app.timeline.previousAudioKeyframe()
                    }
                    FtButton {
                        objectName: "nextAudioKeyframe"
                        text: qsTr("Next point")
                        Layout.fillWidth: true
                        enabled: panel.automation.hasNext || false
                        onClicked: panel.app.timeline.nextAudioKeyframe()
                    }
                }
                CopyPreviousPointControl {
                    buttonName: "copyPreviousAudioKeyframe"
                    actionName: qsTr("Copy previous volume keyframe to playhead")
                    automation: panel.automation
                    trackLocked: panel.clip.locked || false
                    onCopyRequested: panel.app.timeline.copyPreviousAudioKeyframeToPlayhead()
                }
                FtButton {
                    objectName: "clearAudioKeyframes"
                    text: qsTr("Clear all volume points")
                    enabled: (panel.automation.count || 0) > 0
                    onClicked: panel.app.timeline.clearSelectedAudioKeyframes()
                }
                Text {
                    text: qsTr("Projects with volume points require an editor build that supports volume automation.")
                    color: Theme.textFaint
                    font.pixelSize: Theme.fontSizeSmall
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }
            }

            // ---- Fades ----
            ColumnLayout {
                visible: panel.hasClip
                enabled: !panel.clip.locked
                Layout.fillWidth: true
                spacing: Theme.spacingS
                Rectangle { Layout.fillWidth: true; height: 1; color: Theme.border }
                Text { text: qsTr("Fades"); color: Theme.text; font.weight: Font.DemiBold; font.pixelSize: Theme.fontSize }
                ValueSlider {
                    label: qsTr("Fade in")
                    from: 0; to: Math.max(1, (panel.clip.duration || 1) - (panel.clip.fadeOut || 0)); stepSize: 1; defaultValue: 0
                    value: panel.clip.fadeIn || 0
                    format: v => (v / panel.fps).toFixed(2) + " s"
                    onMoved: v => panel.setProp("fadeIn", Math.round(v))
                    onCommitted: panel.app.timeline.endEdit()
                }
                ValueSlider {
                    label: qsTr("Fade out")
                    from: 0; to: Math.max(1, (panel.clip.duration || 1) - (panel.clip.fadeIn || 0)); stepSize: 1; defaultValue: 0
                    value: panel.clip.fadeOut || 0
                    format: v => (v / panel.fps).toFixed(2) + " s"
                    onMoved: v => panel.setProp("fadeOut", Math.round(v))
                    onCommitted: panel.app.timeline.endEdit()
                }
            }

            // ---- Transform animation ----
            ColumnLayout {
                objectName: "transformKeyframeControls"
                visible: panel.hasClip && panel.clip.hasVideo
                enabled: !panel.clip.locked
                Layout.fillWidth: true
                spacing: Theme.spacingS
                Rectangle { Layout.fillWidth: true; height: 1; color: Theme.border }
                Text {
                    text: qsTr("Transform")
                    color: Theme.text
                    font.weight: Font.DemiBold
                    font.pixelSize: Theme.fontSize
                }
                Text {
                    text: qsTr("%1 points (%2 within this trim). Changes create a point at the playhead.")
                              .arg(panel.transformAutomation.count || 0).arg(panel.transformAutomation.visibleCount || 0)
                    color: Theme.textMuted
                    font.pixelSize: Theme.fontSizeSmall
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }
                Text {
                    visible: !(panel.transformAutomation.canEdit || false)
                    text: (panel.transformAutomation.available || false)
                              ? qsTr("Pause with the playhead inside this clip to edit its transform.")
                              : qsTr("The video transform filter is unavailable. Reset transforms to remove the animation.")
                    color: Theme.textFaint
                    font.pixelSize: Theme.fontSizeSmall
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }
                ColumnLayout {
                    enabled: panel.transformAutomation.canEdit || false
                    Layout.fillWidth: true
                    spacing: Theme.spacingS
                    ValueSlider {
                        objectName: "transformPositionX"
                        label: qsTr("Horizontal position")
                        from: -4; to: 4; stepSize: 0.001; defaultValue: 0
                        value: panel.transformAutomation.x || 0
                        format: v => (v * 100).toFixed(1) + "%"
                        onMoved: v => panel.app.timeline.setTransformComponent("x", v)
                        onCommitted: panel.app.timeline.endEdit()
                    }
                    ValueSlider {
                        objectName: "transformPositionY"
                        label: qsTr("Vertical position")
                        from: -4; to: 4; stepSize: 0.001; defaultValue: 0
                        value: panel.transformAutomation.y || 0
                        format: v => (v * 100).toFixed(1) + "%"
                        onMoved: v => panel.app.timeline.setTransformComponent("y", v)
                        onCommitted: panel.app.timeline.endEdit()
                    }
                    ValueSlider {
                        objectName: "transformScale"
                        label: qsTr("Scale")
                        from: 0.01; to: 10; stepSize: 0.01; defaultValue: 1
                        value: panel.transformAutomation.scale === undefined ? 1 : panel.transformAutomation.scale
                        format: v => Math.round(v * 100) + "%"
                        onMoved: v => panel.app.timeline.setTransformComponent("scale", v)
                        onCommitted: panel.app.timeline.endEdit()
                    }
                    ValueSlider {
                        objectName: "transformRotation"
                        label: qsTr("Clockwise rotation")
                        from: -3600; to: 3600; stepSize: 1; defaultValue: 0
                        value: panel.transformAutomation.rotation || 0
                        format: v => v.toFixed(0) + "°"
                        onMoved: v => panel.app.timeline.setTransformComponent("rotation", v)
                        onCommitted: panel.app.timeline.endEdit()
                    }
                }
                FtCheckBox {
                    objectName: "showTransformHandles"
                    text: qsTr("Show monitor handles")
                    enabled: panel.transformAutomation.available || false
                    checked: panel.app.timeline.transformHandlesVisible
                    onToggled: panel.app.timeline.transformHandlesVisible = checked
                }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: Theme.spacingS
                    FtButton {
                        objectName: "addTransformKeyframe"
                        text: qsTr("Add point")
                        Layout.fillWidth: true
                        enabled: (panel.transformAutomation.canEdit || false) && !(panel.transformAutomation.atKeyframe || false)
                        onClicked: panel.app.timeline.addTransformKeyframeAtPlayhead()
                    }
                    FtButton {
                        objectName: "removeTransformKeyframe"
                        text: qsTr("Remove point")
                        Layout.fillWidth: true
                        enabled: (panel.transformAutomation.canEdit || false) && (panel.transformAutomation.atKeyframe || false)
                        onClicked: panel.app.timeline.removeTransformKeyframeAtPlayhead()
                    }
                }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: Theme.spacingS
                    FtButton {
                        objectName: "previousTransformKeyframe"
                        text: qsTr("Previous point")
                        Layout.fillWidth: true
                        enabled: panel.transformAutomation.hasPrevious || false
                        onClicked: panel.app.timeline.previousTransformKeyframe()
                    }
                    FtButton {
                        objectName: "nextTransformKeyframe"
                        text: qsTr("Next point")
                        Layout.fillWidth: true
                        enabled: panel.transformAutomation.hasNext || false
                        onClicked: panel.app.timeline.nextTransformKeyframe()
                    }
                }
                CopyPreviousPointControl {
                    buttonName: "copyPreviousTransformKeyframe"
                    actionName: qsTr("Copy previous transform keyframe to playhead")
                    automation: panel.transformAutomation
                    trackLocked: panel.clip.locked || false
                    onCopyRequested: panel.app.timeline.copyPreviousTransformKeyframeToPlayhead()
                }
                FtButton {
                    id: holdTransformButton
                    objectName: "holdTransformSegment"
                    text: qsTr("Hold to next point")
                    Layout.fillWidth: true
                    enabled: panel.transformAutomation.canHoldSegment || false
                    hoverEnabled: true
                    readonly property string actionTip: qsTr("Hold the starting transform until the next point. Adds one point just before it without changing existing points.")
                    readonly property string unavailableReason: {
                        if (panel.clip.locked)
                            return qsTr("Unlock the track to hold a segment.")
                        if (!(panel.transformAutomation.available || false))
                            return qsTr("Transform editing is unavailable for this clip.")
                        if (!(panel.transformAutomation.canEdit || false))
                            return qsTr("Pause with the playhead inside this clip to hold a segment.")
                        return qsTr("A hold needs two consecutive visible points with a frame between them.")
                    }
                    Accessible.description: enabled ? actionTip : unavailableReason
                    ToolTip.visible: hovered && enabled
                    ToolTip.text: actionTip
                    onClicked: panel.app.timeline.holdTransformSegmentAtPlayhead()
                }
                Text {
                    visible: (panel.transformAutomation.canEdit || false) && !holdTransformButton.enabled
                    text: holdTransformButton.unavailableReason
                    color: Theme.textMuted
                    font.pixelSize: Theme.fontSizeSmall
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }
                FtButton {
                    objectName: "clearTransformKeyframes"
                    text: qsTr("Reset all transforms")
                    enabled: (panel.transformAutomation.count || 0) > 0
                    onClicked: panel.app.timeline.clearSelectedTransformKeyframes()
                }
                ColumnLayout {
                    id: transformEaseControls
                    Layout.fillWidth: true
                    spacing: Theme.spacingS

                    readonly property bool canBake: panel.transformAutomation.canBakeEaseSegment || false
                    readonly property int pointCount: panel.transformAutomation.bakeEasePointCount || 0
                    readonly property string actionTip: qsTr("Bake the selected easing into ordinary transform points you can edit.")
                    readonly property string disabledReason: {
                        if (panel.clip.locked)
                            return qsTr("Unlock the track to bake easing.")
                        if (!(panel.transformAutomation.available || false))
                            return qsTr("Transform editing is unavailable for this clip.")
                        if (!(panel.transformAutomation.canEdit || false))
                            return qsTr("Pause with the playhead inside this clip to bake easing.")
                        return qsTr("Baking needs two consecutive visible points with room between them.")
                    }

                    Text {
                        text: qsTr("Easing style")
                        color: Theme.textMuted
                        font.pixelSize: Theme.fontSizeSmall
                        Layout.fillWidth: true
                    }
                    ComboBox {
                        id: transformEasePicker
                        objectName: "transformEaseMode"
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        enabled: transformEaseControls.canBake
                        model: [qsTr("Ease In"), qsTr("Ease Out"), qsTr("Ease In-Out")]
                        Accessible.name: qsTr("Transform easing style")
                    }
                    FtButton {
                        objectName: "bakeTransformEase"
                        text: qsTr("Bake easing")
                        Layout.fillWidth: true
                        enabled: transformEaseControls.canBake
                        hoverEnabled: true
                        Accessible.description: transformEaseControls.canBake
                                                ? transformEaseControls.actionTip
                                                : transformEaseControls.disabledReason
                        ToolTip.visible: hovered && enabled
                        ToolTip.text: transformEaseControls.actionTip
                        onClicked: panel.app.timeline.bakeTransformEaseAtPlayhead(transformEasePicker.currentIndex)
                    }
                    Text {
                        objectName: "transformEaseStatus"
                        text: {
                            if (!transformEaseControls.canBake)
                                return transformEaseControls.disabledReason
                            if (transformEaseControls.pointCount === 1)
                                return qsTr("Adds 1 editable transform point.")
                            if (transformEaseControls.pointCount > 1)
                                return qsTr("Adds %1 editable transform points.").arg(transformEaseControls.pointCount)
                            return transformEaseControls.actionTip
                        }
                        color: Theme.textMuted
                        font.pixelSize: Theme.fontSizeSmall
                        wrapMode: Text.WordWrap
                        Layout.fillWidth: true
                    }
                }
                Text {
                    text: qsTr("One point applies to the whole clip; add more to animate. Positive position moves right/down from the canvas centre. Rotation includes full turns.")
                    color: Theme.textFaint
                    font.pixelSize: Theme.fontSizeSmall
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }
            }

            // ---- Opacity automation ----
            ColumnLayout {
                objectName: "opacityKeyframeControls"
                visible: panel.hasClip && panel.clip.hasVideo
                enabled: !panel.clip.locked
                Layout.fillWidth: true
                spacing: Theme.spacingS
                Rectangle { Layout.fillWidth: true; height: 1; color: Theme.border }
                Text {
                    text: qsTr("Opacity Keyframes")
                    color: Theme.text
                    font.weight: Font.DemiBold
                    font.pixelSize: Theme.fontSize
                }
                Text {
                    text: qsTr("%1 points (%2 within this trim). Opacity combines with clip opacity, source transparency and fades.")
                              .arg(panel.opacityAutomation.count || 0).arg(panel.opacityAutomation.visibleCount || 0)
                    color: Theme.textMuted
                    font.pixelSize: Theme.fontSizeSmall
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }
                Text {
                    visible: !(panel.opacityAutomation.canEdit || false)
                    text: (panel.opacityAutomation.available || false)
                              ? qsTr("Pause with the playhead inside this clip to edit a point.")
                              : qsTr("The video alpha filter is unavailable. Clear opacity points to remove this automation.")
                    color: Theme.textFaint
                    font.pixelSize: Theme.fontSizeSmall
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }
                ValueSlider {
                    objectName: "opacityKeyframeLevel"
                    label: qsTr("Keyframe opacity")
                    from: 0; to: 1; stepSize: 0.01; defaultValue: 1
                    value: (panel.opacityAutomation.opacity === undefined ? 1 : panel.opacityAutomation.opacity)
                    enabled: (panel.opacityAutomation.canEdit || false) && (panel.opacityAutomation.atKeyframe || false)
                    format: v => Math.round(v * 100) + "%"
                    onMoved: v => panel.app.timeline.setOpacityKeyframeAtPlayhead(v)
                    onCommitted: panel.app.timeline.endEdit()
                }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: Theme.spacingS
                    FtButton {
                        objectName: "addOpacityKeyframe"
                        text: qsTr("Add point")
                        Layout.fillWidth: true
                        enabled: (panel.opacityAutomation.canEdit || false) && !(panel.opacityAutomation.atKeyframe || false)
                        onClicked: {
                            panel.app.timeline.endEdit()
                            panel.app.timeline.setOpacityKeyframeAtPlayhead((panel.opacityAutomation.opacity === undefined ? 1 : panel.opacityAutomation.opacity))
                            panel.app.timeline.endEdit()
                        }
                    }
                    FtButton {
                        objectName: "removeOpacityKeyframe"
                        text: qsTr("Remove point")
                        Layout.fillWidth: true
                        enabled: (panel.opacityAutomation.canEdit || false) && (panel.opacityAutomation.atKeyframe || false)
                        onClicked: panel.app.timeline.removeOpacityKeyframeAtPlayhead()
                    }
                }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: Theme.spacingS
                    FtButton {
                        objectName: "previousOpacityKeyframe"
                        text: qsTr("Previous point")
                        Layout.fillWidth: true
                        enabled: panel.opacityAutomation.hasPrevious || false
                        onClicked: panel.app.timeline.previousOpacityKeyframe()
                    }
                    FtButton {
                        objectName: "nextOpacityKeyframe"
                        text: qsTr("Next point")
                        Layout.fillWidth: true
                        enabled: panel.opacityAutomation.hasNext || false
                        onClicked: panel.app.timeline.nextOpacityKeyframe()
                    }
                }
                CopyPreviousPointControl {
                    buttonName: "copyPreviousOpacityKeyframe"
                    actionName: qsTr("Copy previous opacity keyframe to playhead")
                    automation: panel.opacityAutomation
                    trackLocked: panel.clip.locked || false
                    onCopyRequested: panel.app.timeline.copyPreviousOpacityKeyframeToPlayhead()
                }
                FtButton {
                    objectName: "clearOpacityKeyframes"
                    text: qsTr("Clear all opacity points")
                    enabled: (panel.opacityAutomation.count || 0) > 0
                    onClicked: panel.app.timeline.clearSelectedOpacityKeyframes()
                }
                Text {
                    text: qsTr("Accent squares show opacity points; white diamonds show volume points. Projects with opacity points require a compatible editor build.")
                    color: Theme.textFaint
                    font.pixelSize: Theme.fontSizeSmall
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }
            }

            // ---- Picture ----
            ColumnLayout {
                visible: panel.hasClip && panel.clip.hasVideo
                enabled: !panel.clip.locked
                Layout.fillWidth: true
                spacing: Theme.spacingS
                Rectangle { Layout.fillWidth: true; height: 1; color: Theme.border }
                RowLayout {
                    Layout.fillWidth: true
                    Text { text: qsTr("Picture"); color: Theme.text; font.weight: Font.DemiBold; font.pixelSize: Theme.fontSize; Layout.fillWidth: true }
                    IconButton {
                        iconName: "undo"
                        tip: qsTr("Reset picture adjustments")
                        onClicked: panel.app.timeline.resetPictureAdjustments(panel.clip.clipId)
                    }
                }
                ValueSlider {
                    label: qsTr("Opacity")
                    from: 0; to: 1; defaultValue: 1
                    value: panel.clip.opacity === undefined ? 1 : panel.clip.opacity
                    format: v => Math.round(v * 100) + " %"
                    onMoved: v => panel.setProp("opacity", v)
                    onCommitted: panel.app.timeline.endEdit()
                }
                ColumnLayout {
                    Layout.fillWidth: true
                    visible: panel.clip.adjustmentsAvailable || false
                    spacing: Theme.spacingS
                    ValueSlider {
                        label: qsTr("Brightness")
                        from: -1; to: 1; defaultValue: 0
                        value: panel.clip.brightness || 0
                        format: v => (v >= 0 ? "+" : "") + v.toFixed(2)
                        onMoved: v => panel.setProp("brightness", v)
                        onCommitted: panel.app.timeline.endEdit()
                    }
                    ValueSlider {
                        label: qsTr("Contrast")
                        from: 0; to: 2; defaultValue: 1
                        value: panel.clip.contrast === undefined ? 1 : panel.clip.contrast
                        format: v => v.toFixed(2)
                        onMoved: v => panel.setProp("contrast", v)
                        onCommitted: panel.app.timeline.endEdit()
                    }
                    ValueSlider {
                        label: qsTr("Saturation")
                        from: 0; to: 3; defaultValue: 1
                        value: panel.clip.saturation === undefined ? 1 : panel.clip.saturation
                        format: v => v.toFixed(2)
                        onMoved: v => panel.setProp("saturation", v)
                        onCommitted: panel.app.timeline.endEdit()
                    }
                }
                Text {
                    visible: !(panel.clip.adjustmentsAvailable || false)
                    text: qsTr("Brightness, contrast and saturation need the FFmpeg “eq” filter, which is not available in this installation.")
                    color: Theme.textFaint
                    font.pixelSize: Theme.fontSizeSmall
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }
            }
        }
    }
}
