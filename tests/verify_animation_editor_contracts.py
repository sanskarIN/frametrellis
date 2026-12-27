# SPDX-License-Identifier: GPL-3.0-or-later
"""Check the previous-keyframe Inspector routes without a Qt/MLT SDK.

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


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--self-test", action="store_true",
                        help="also verify three in-memory fault controls")
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[1]
    try:
        source = tuple((root / name).read_text(encoding="utf-8-sig") for name in FILES)
    except (OSError, UnicodeError) as error:
        print(f"animation contract: {error}", file=sys.stderr)
        return 1
    errors = verify(*source)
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
    if errors:
        for error in errors:
            print(f"animation contract: {error}", file=sys.stderr)
        return 1
    print("PASS: three Inspector copy routes; typed edit checks and source-level undo boundaries."
          + (" Three in-memory fault controls rejected." if args.self_test else ""))
    return 0


if __name__ == "__main__":
    sys.exit(main())
