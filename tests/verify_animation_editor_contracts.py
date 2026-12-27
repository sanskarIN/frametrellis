# SPDX-License-Identifier: GPL-3.0-or-later
"""Check Inspector copy and optional easing source contracts without a Qt/MLT SDK.

This narrow source guard catches disconnected or crossed routes and mismatched
copy policy wording. It is not a QML parser, C++ test or runtime validation.
"""
from __future__ import annotations

import argparse
from pathlib import Path
import re
import sys


FILES = (
    "src/ui/timeline_controller.h",
    "src/ui/timeline_controller.cpp",
    "src/ui/qml/panels/InspectorPanel.qml",
)
EASING_FILES = (
    "src/timeline/keyframe_ease_plan.h",
    "src/editing/timeline_edits.cpp",
    "src/timeline/timeline.cpp",
)
CHANNELS = (
    ("Audio", "audio", "automation", "decibels"),
    ("Opacity", "opacity", "opacityAutomation", "opacity"),
    ("Transform", "transform", "transformAutomation", "value"),
)
LEXEME = re.compile(r'"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|//[^\n]*|/\*.*?\*/', re.S)


def blank(token: re.Match[str]) -> str:
    return "".join("\n" if char == "\n" else " " for char in token.group())


def without_comments(text: str) -> str:
    return LEXEME.sub(
        lambda token: blank(token) if token.group().startswith(("//", "/*"))
        else token.group(),
        text,
    )


def blocks(text: str, start: str) -> list[str]:
    """Extract balanced bodies with comments and quote contents ignored."""
    mask = LEXEME.sub(blank, text)
    result = []
    for match in re.finditer(start + r"\s*\{", mask):
        depth = 1
        for index in range(match.end(), len(mask)):
            if mask[index] == "{":
                depth += 1
            elif mask[index] == "}":
                depth -= 1
                if depth == 0:
                    result.append(without_comments(text[match.end():index]))
                    break
        else:
            raise ValueError(f"missing matching brace for {start}")
    return result


def unique(text: str, start: str) -> str:
    found = blocks(text, start)
    if len(found) != 1:
        raise ValueError(f"expected one body for {start}, found {len(found)}")
    return found[0]


def contains(text: str, part: str) -> bool:
    """Match source tokens while tolerating wrapping or indentation changes."""
    return re.sub(r"\s+", "", part) in re.sub(r"\s+", "", text)


def verify(header: str, implementation: str, inspector: str) -> list[str]:
    errors = []

    def check(ok: bool, message: str) -> None:
        if not ok:
            errors.append(message)

    header = without_comments(header)
    try:
        component = unique(inspector, r"\bcomponent\s+CopyPreviousPointControl\s*:\s*ColumnLayout")
        instances = blocks(inspector, r"\bCopyPreviousPointControl")
        selector = unique(implementation, r"\bpreviousVisibleKeyframeToCopy\([^{};]*\)")
        isolated = unique(implementation, r"\bbool\s+executeIsolatedKeyframeCopy\([^{};]*\)")
        check(len(instances) == len(CHANNELS),
              "expected exactly three Inspector copy-control instances")
        for fragment in (
            "automation.canCopyPrevious",
            "enabled: copyControl.canCopy",
            "objectName: copyControl.buttonName",
            "Accessible.name: copyControl.actionName",
            "Accessible.description: copyControl.canCopy",
            "onClicked: copyControl.copyRequested()",
        ):
            check(contains(component, fragment), f"shared control missing {fragment}")
        for fragment in (
            "points.size() >= limit",
            "sourceFrame < clip.sourceIn",
            "sourceFrame >= clip.sourceOut()",
            "target->sourceFrame == sourceFrame",
            "previous->sourceFrame >= clip.sourceIn",
        ):
            check(contains(selector, fragment), f"copy selector missing {fragment}")
        check(not re.search(r"existing\s+point.{0,40}\breplaced\b", component, re.I),
              "Inspector promises replacement but exact destination occupancy is rejected")
        boundaries = list(re.finditer(r"\bbreakMerge\s*\(", isolated))
        execute = re.search(r"\bproject\s*->\s*execute\s*\(", isolated)
        check(len(boundaries) == 2 and execute is not None
              and boundaries[0].start() < execute.start() < boundaries[1].start(),
              "copy must break undo merging on both sides of project execution")

        for title, lower, qml_property, field in CHANNELS:
            call = f"copyPrevious{title}KeyframeToPlayhead"
            button = f"copyPrevious{title}Keyframe"
            check(contains(header, f"Q_INVOKABLE bool {call}();"), f"{title}: missing QML method")
            bound = [body for body in instances if contains(body, f'buttonName: "{button}"')]
            check(len(bound) == 1, f"{title}: missing or duplicate named Inspector control")
            if len(bound) == 1:
                check(contains(bound[0], f"automation: panel.{qml_property}"),
                      f"{title}: wrong automation availability source")
                check(contains(bound[0], f"onCopyRequested: panel.app.timeline.{call}()"),
                      f"{title}: wrong click destination")
            point_arguments = f"clip->{lower}Keyframes, *clip, sourceFrame, kMax{title}Keyframes"
            getter = unique(implementation, rf"\bTimelineController::{lower}Automation\(\)\s*const")
            check(contains(getter, 'QStringLiteral("canCopyPrevious")')
                  and contains(getter, "canEdit && previousVisibleKeyframeToCopy(")
                  and contains(getter, point_arguments),
                  f"{title}: enabled state must use its typed selector and edit permission")
            method = unique(implementation, rf"\bTimelineController::{call}\(\)")
            check(contains(method, f'{lower}Automation().value(QStringLiteral("canCopyPrevious"))')
                  and contains(method, point_arguments),
                  f"{title}: direct call must recheck shared availability and typed bounds")
            edit_call = f"edits::set{title}Keyframe(clip->id, sourceFrame, previous->{field})"
            check(contains(method, "executeIsolatedKeyframeCopy(")
                  and contains(method, edit_call),
                  f"{title}: copy must execute the typed edit with the previous exact value")
    except ValueError as error:
        errors.append(str(error))
    return errors


def verify_easing(
    header: str, implementation: str, inspector: str, plan_header: str,
    edit_factory: str, timeline: str,
) -> list[str]:
    errors = []

    def check(ok: bool, message: str) -> None:
        if not ok:
            errors.append(message)

    try:
        check(contains(without_comments(header),
                       "Q_INVOKABLE bool bakeTransformEaseAtPlayhead(int mode);"),
              "easing: method missing from QML interface")
        group_start = r"\bColumnLayout(?=\s*\{\s*id:\s*transformEaseControls\b)"
        controls = blocks(inspector, group_start)
        check(len(controls) == 1, "easing: missing or duplicate Inspector control group")
        if len(controls) == 1:
            control = controls[0]
            button = unique(control, r"\bFtButton")
            picker = unique(control, r"\bComboBox")
            for text in (
                "readonly property bool canBake: panel.transformAutomation.canBakeEaseSegment",
                "readonly property int pointCount: panel.transformAutomation.bakeEasePointCount",
            ):
                check(contains(control, text), f"easing: wrong Inspector data binding: {text}")
            options = 'model: [qsTr("Ease In"), qsTr("Ease Out"), qsTr("Ease In-Out")]'
            check(contains(picker, "id: transformEasePicker") and contains(picker, options),
                  "easing: picker order does not match mode values")
            route = "bakeTransformEaseAtPlayhead(transformEasePicker.currentIndex)"
            check(contains(button, 'objectName: "bakeTransformEase"')
                  and contains(button, "enabled: transformEaseControls.canBake")
                  and contains(button, "onClicked: panel.app.timeline." + route),
                  "easing: wrong Inspector click destination or enablement")
        getter = unique(implementation, r"\bTimelineController::transformAutomation\(\)\s*const")
        check(contains(getter, "const auto ease = transformEasePlan(*clip, sourceFrame);")
              and contains(getter, "const bool canBakeEase = canEdit && ease.has_value();")
              and contains(getter, '{QStringLiteral("canBakeEaseSegment"), canBakeEase}')
              and contains(getter, '{QStringLiteral("bakeEasePointCount"), '
                           "canBakeEase ? static_cast<int>(ease->interiorCount) : 0}"),
              "easing: availability and visible count must share the guarded plan")
        mode = unique(implementation, r"\btransformEaseMode\(int\s+mode\)")
        for value, name in enumerate(("In", "Out", "InOut")):
            check(contains(mode, f"case {value}: return TransformEase::{name};"),
                  f"easing: incorrect mapping for option {value}")
        check(contains(mode, "default: return std::nullopt;"), "easing: unknown mode must fail")
        plan = unique(plan_header, r"\bplanVisibleKeyframeEase\([^{};]*\)")
        for fragment in (
            "sourceFrame < sourceIn",
            "sourceFrame >= sourceOut",
            "right->sourceFrame >= sourceOut",
            "left->sourceFrame < sourceIn",
            "count > static_cast<Frame>(kMaxTransformEaseInteriorPoints)",
            "interiorCount > capacity - points.size()",
        ):
            check(contains(plan, fragment),
                  f"easing: plan upper/lower/cap guard missing: {fragment}")
        check(contains(plan, "std::upper_bound(")
              and contains(plan, "const auto left = std::prev(right);"),
              "easing: planner must select the consecutive pair around the playhead")
        bake_signature = r"\bTimelineController::bakeTransformEaseAtPlayhead\(int\s+mode\)"
        method = unique(implementation, bake_signature)
        check(contains(method, "left = clip->transformKeyframes[plan->leftIndex];")
              and contains(method, "right = clip->transformKeyframes[plan->leftIndex + 1];"),
              "easing: sampling across a different or skipped keyframe segment")
        for fragment in (
            'transformAutomation().value(QStringLiteral("canBakeEaseSegment")).toBool()',
            "const auto plan = transformEasePlan(*clip, sourceFrame);",
            "for (FrameCount offset = 1; offset < span; ++offset)",
            "baked.push_back({left.sourceFrame + offset, value});",
            "edits::insertTransformKeyframes(clip->id, std::move(baked))",
        ):
            check(contains(method, fragment),
                  f"easing: interior bake or edit guard missing: {fragment}")
        check(all(contains(method, f"std::lerp(left.value.{part}, right.value.{part}, *fraction)")
                  for part in ("x", "y", "scale", "rotation")),
              "easing: all four values must use their own source channels")
        publishes = list(re.finditer(r"\bm_project\s*->\s*execute\s*\(", method))
        breaks = list(re.finditer(r"\bbreakMerge\s*\(", method))
        loop = unique(method, r"\bfor\s*\(FrameCount\s+offset\s*=\s*1;[^()]*\)")
        check(len(publishes) == 1 and len(breaks) == 2
              and breaks[0].start() < publishes[0].start() < breaks[1].start()
              and not re.search(r"\b(?:execute|breakMerge)\s*\(", loop)
              and contains(method, "return applied;"),
              "easing: one atomic undo entry is required; no execution inside the sample loop")
        factory = unique(edit_factory, r"\binsertTransformKeyframes\([^{};]*\)")
        typed_factory_call = "return timeline.insertTransformKeyframes(clipId, keyframes, sources);"
        check(contains(factory, "return command(")
              and contains(factory, typed_factory_call)
              and len(re.findall(r"\bcommand\s*\(", factory)) == 1,
              "easing: expected one wrapped timeline command")
        model = unique(timeline, r"\bTimeline::insertTransformKeyframes\([^{};]*\)")
        dense = re.sub(r"\s+", "", model)
        required_before_write = (
            "keyframes.size()>maxKeys-existing.size()",
            "validateTransformKeyframes(keyframes,kMaxTimelineFrames)",
            "keyframes.front().sourceFrame<clip.sourceIn",
            "keyframes.back().sourceFrame>=clip.sourceOut()",
            "std::merge(",
            "std::adjacent_find(",
            "ErrorCode::Conflict",
        )
        write = "clip.transformKeyframes=std::move(merged);"
        check(dense.count(write) == 1 and all(
            0 <= dense.find(fragment) < dense.find(write) for fragment in required_before_write),
            "easing: timeline atomic write must follow cap/trim/merge/collision checks")
    except ValueError as error:
        errors.append(str(error))
    return errors


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--self-test", action="store_true",
                        help="also verify applicable in-memory fault controls")
    parser.add_argument("--require-easing", action="store_true",
                        help="refuse when the easing feature source is absent")
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[1]
    try:
        source = tuple((root / name).read_text(encoding="utf-8-sig") for name in FILES)
    except (OSError, UnicodeError) as error:
        print(f"animation contract: {error}", file=sys.stderr)
        return 1
    errors = verify(*source)
    active = args.require_easing or any("bakeTransformEaseAtPlayhead" in text for text in source)
    easing_source: tuple[str, str, str] | None = None
    if active:
        try:
            easing_source = tuple((root / name).read_text(encoding="utf-8-sig")
                                  for name in EASING_FILES)
            errors.extend(verify_easing(*source, *easing_source))
        except (OSError, UnicodeError) as error:
            errors.append(f"easing source not available: {error}")
    if args.self_test and not errors:
        header, implementation, inspector = source
        mutations = (
            ((header, implementation, inspector.replace(
                "onCopyRequested: panel.app.timeline.copyPreviousAudioKeyframeToPlayhead()",
                "onCopyRequested: panel.app.timeline.copyPreviousOpacityKeyframeToPlayhead()",
                1)), "wrong click destination"),
            ((header, implementation.replace("project->document()->breakMerge();", "", 1),
              inspector), "break undo merging"),
            ((header, implementation, inspector.replace(
                "readonly property string copyDescription:",
                'readonly property string copyDescription: '
                '"An existing point there is replaced." + ',
                1)), "promises replacement"),
        )
        for changed, expected in mutations:
            if changed == source or not any(expected in error for error in verify(*changed)):
                errors.append(f"negative control did not detect: {expected}")
        if easing_source is not None:
            plan, factory, timeline = easing_source
            bake_route = "onClicked: panel.app.timeline.bakeTransformEaseAtPlayhead"
            wrong_route = "onClicked: panel.app.timeline.copyPreviousTransformKeyframeToPlayhead"
            triple = (
                ((header, implementation, inspector.replace(
                    bake_route, wrong_route,
                    1), plan, factory, timeline), "wrong Inspector click destination"),
                ((header, implementation.replace(
                    "right = clip->transformKeyframes[plan->leftIndex + 1];",
                    "right = clip->transformKeyframes[plan->leftIndex + 2];", 1),
                    inspector, plan, factory, timeline), "skipped keyframe segment"),
                ((header, implementation, inspector, plan.replace(
                    "right->sourceFrame >= sourceOut", "right->sourceFrame > sourceOut", 1),
                    factory, timeline), "plan upper/lower/cap guard"),
                ((header, implementation.replace(
                    "baked.push_back({left.sourceFrame + offset, value});",
                    "baked.push_back({left.sourceFrame + offset, value});\n"
                    "m_project->execute(edits::setTransformKeyframe("
                    "clip->id, sourceFrame, value));",
                    1), inspector, plan, factory, timeline), "one atomic undo entry"),
            )
            for changed, expected in triple:
                if changed == (*source, *easing_source) or not any(
                    expected in error for error in verify_easing(*changed)
                ):
                    errors.append(f"easing negative control did not detect: {expected}")
    if errors:
        for error in errors:
            print(f"animation contract: {error}", file=sys.stderr)
        return 1
    print("PASS: three Inspector copy routes; typed edit checks and source-level undo boundaries.")
    if active:
        print("PASS: easing Inspector route, bounded segment and one atomic multi-point edit.")
    if args.self_test:
        print(f"PASS: {7 if active else 3} in-memory fault controls rejected.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
