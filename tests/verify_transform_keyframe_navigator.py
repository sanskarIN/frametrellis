# SPDX-License-Identifier: GPL-3.0-or-later
"""Check the transform keyframe's read-only Inspector route without Qt or MLT.

This is a source contract, not a compiler, QML runtime test or playback test.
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
QUOTES_AND_COMMENTS = re.compile(
    r'"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|//[^\n]*|/\*.*?\*/', re.S,
)
TOKEN = re.compile(
    r'"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|[\w]+|::|->|>=|<=|==|!=|&&|\|\||=>|[^\s]',
)


def blank(token: re.Match[str]) -> str:
    return "".join("\n" if char == "\n" else " " for char in token.group())


def uncomment(text: str) -> str:
    return QUOTES_AND_COMMENTS.sub(
        lambda token: blank(token) if token.group().startswith(("//", "/*")) else token.group(),
        text,
    )


def tokens(text: str) -> list[str]:
    return TOKEN.findall(uncomment(text))


def has(text: str, fragment: str) -> bool:
    got, want = tokens(text), tokens(fragment)
    return any(got[i:i + len(want)] == want for i in range(len(got) - len(want) + 1))


def bodies(text: str, signature: str) -> list[str]:
    """Return balanced bodies without treating quoted or comment braces as syntax."""
    mask = QUOTES_AND_COMMENTS.sub(blank, text)
    found = []
    for match in re.finditer(signature + r"\s*\{", mask):
        depth = 1
        for i in range(match.end(), len(text)):
            if mask[i] == "{":
                depth += 1
            elif mask[i] == "}":
                depth -= 1
                if depth == 0:
                    found.append(uncomment(text[match.end():i]))
                    break
        else:
            raise ValueError(f"unbalanced scope after {signature}")
    return found


def method(implementation: str, name: str) -> str:
    found = bodies(
        implementation, rf"\bTimelineController\s*::\s*{name}\s*\([^{{}};]*\)(?:\s*const)?",
    )
    if len(found) != 1:
        raise ValueError(f"expected one implementation of {name}, found {len(found)}")
    return found[0]


def verify(header: str, implementation: str, inspector: str) -> list[str]:
    errors = []

    def check(ok: bool, error: str) -> None:
        if not ok:
            errors.append(error)

    try:
        header = uncomment(header)
        prop = re.search(
            r"\bQ_PROPERTY\s*\(\s*QVariantList\s+transformKeyframeStops\s+"
            r"READ\s+transformKeyframeStops\s+NOTIFY\s+(\w+)\s*\)", header,
        )
        check(prop is not None, "stops must be exposed as a notified, read-only list")
        check(re.search(r"\bQ_INVOKABLE\s+bool\s+seekToTransformKeyframe\s*\(", header)
              is not None, "seek route must be invokable from the Inspector")
        if prop is not None:
            notify = re.escape(prop[1])
            code = uncomment(implementation)
            check(not re.search(
                rf"\bconnect\s*\(\s*m_playback\b[^;]*"
                rf"PlaybackController\s*::\s*(?:positionChanged|playingChanged)\b"
                rf"[^;]*\b{notify}\b", code,
            ), "stop-list notifier must not be driven by playback ticks or play/pause")
            for function in ("onProjectChanged", "select", "clearSelection"):
                check(has(method(code, function), f"emit {prop[1]}();"),
                      f"stop-list notifier must refresh after {function}")
        stops = method(implementation, "transformKeyframeStops")
        stop_contracts = (
            ("singleSelectedClip()", "stops must use a single current clip"),
            ("!clip || !track || track->locked", "stop list must be empty on a locked track"),
            ("point.sourceFrame < clip->sourceIn", "stop-list lower trim guard missing"),
            ("point.sourceFrame >= sourceOut", "stop-list upper trim guard missing"),
            ("sourceOut = clip->sourceOut()", "stop-list must use the current trim end"),
            ("clip->start + (point.sourceFrame - clip->sourceIn)",
             "stop-list must convert source frames with the current clip offset"),
            ('{QStringLiteral("clipId"), clip->id}', "stop row lacks a stable clip identifier"),
            ('{QStringLiteral("sourceFrame"), static_cast<double>(point.sourceFrame)}',
             "stop row lacks the source-frame address"),
            ('{QStringLiteral("timelineFrame"), static_cast<double>(timelineFrame)}',
             "stop row lacks the computed timeline frame"),
            ('{QStringLiteral("label"), timecode::format(timelineFrame, rate)}',
             "stop row lacks a current timecode label"),
        )
        for fragment, error in stop_contracts:
            check(has(stops, fragment), error)
        check(not re.search(r"\bm_playback\b|\btransformAutomation\s*\(", stops),
              "stop-list computation must not read playback state")
        jump = method(implementation, "seekToTransformKeyframe")
        jump_contracts = (
            ("singleSelectedClip()", "seek must use the current single selection"),
            ("!clip || !track || track->locked", "explicit seek must refuse a locked track"),
            ("clip->id != clipId", "seek must reject a stale clip identifier"),
            ("!validTimelineFrame(sourceFrame)", "seek must reject an invalid frame"),
            ("std::trunc(sourceFrame) != sourceFrame", "seek must reject fractional frames"),
            ("frame < clip->sourceIn", "seek lower trim guard missing"),
            ("frame >= clip->sourceOut()", "seek upper trim guard missing"),
            ("point->sourceFrame != frame", "seek must reject a missing keyframe"),
            ("seekTransformTimelineFrame(clip->start + (frame - clip->sourceIn))",
             "seek must recompute the destination rather than trust a stored timeline frame"),
        )
        for fragment, error in jump_contracts:
            check(has(jump, fragment), error)
        helper = method(implementation, "seekTransformTimelineFrame")
        check(len(re.findall(r"\bseekTransformTimelineFrame\s*\(", jump)) == 1
              and not re.search(r"\bm_playback\s*->\s*seek\s*\(", jump)
              and len(re.findall(r"\bm_playback\s*->\s*seek\s*\(", helper)) == 1,
              "a valid navigation must issue one playback seek")
        commands = r"\bedits\s*::|\b(?:execute|undo|redo|setTransformKeyframe)\s*\("
        check(not re.search(commands, jump + helper), "read-only seek must not execute an edit")
        pickers = [body for body in bodies(inspector, r"\bComboBox")
                   if has(body, 'objectName: "transformKeyframeJump"')]
        check(len(pickers) == 1, "expected a single named Transform navigator")
        if len(pickers) == 1:
            picker = pickers[0]
            for fragment, error in (
                ("model: panel.app.timeline.transformKeyframeStops", "navigator model crossed"),
                ('textRole: "label"', "navigator must show the timecode label"),
                ("enabled: count > 0", "empty transform navigator must be disabled"),
                ("currentIndex: -1", "navigator must not show a preselected stop"),
                ("const row = model[index]", "navigator must resolve the chosen row"),
                ("if (row)", "navigator must avoid routing an invalid index"),
                ("seekToTransformKeyframe(row.clipId, row.sourceFrame)", "navigator route crossed"),
            ):
                check(has(picker, fragment), error)
            check(re.search(r'Accessible\s*\.\s*name\s*:[^\n]*\bkeyframe\b',
                            picker, re.I) is not None,
                  "navigator must tell assistive technology its keyframe purpose")
            handlers = bodies(
                picker, r"\bonActivated\s*:\s*(?:\(\s*index\s*\)|index)\s*=>",
            )
            if not handlers:
                handlers = bodies(picker, r"\bonActivated\s*:\s*function\s*\(\s*index\s*\)")
            check(len(handlers) == 1
                  and len(re.findall(r"\bseekToTransformKeyframe\s*\(", picker)) == 1
                  and has(handlers[0], "seekToTransformKeyframe(row.clipId, row.sourceFrame)"),
                  "only explicit activation may seek")
    except ValueError as error:
        errors.append(str(error))
    return errors


def check_faults(source: tuple[str, str, str]) -> list[str]:
    header, cpp, qml = source
    faults = (
        ((header, cpp, qml.replace("row.clipId, row.sourceFrame",
                                   "row.clipId, row.timelineFrame", 1)), "route crossed"),
        ((header, cpp, qml.replace("onActivated: index =>", "onCurrentIndexChanged: index =>", 1)),
         "only explicit activation"),
        ((header, cpp, qml.replace("enabled: count > 0", "enabled: true", 1)),
         "empty transform navigator"),
        ((header, cpp.replace("point.sourceFrame >= sourceOut", "point.sourceFrame > sourceOut", 1),
          qml), "stop-list upper trim guard"),
        ((header, cpp.replace("seekTransformTimelineFrame(clip->start + (frame - clip->sourceIn));",
                              "m_project->execute(edits::bad());\n"
                              "seekTransformTimelineFrame(clip->start + (frame - clip->sourceIn));",
                              1), qml), "read-only seek"),
        ((header, re.sub(r"clip->id\s*!=\s*clipId\s*\|\|\s*", "", cpp, count=1), qml),
         "stale clip identifier"),
        ((header, re.sub(r"\|\|\s*track->locked\s*\|\|\s*clipId\.isEmpty\(\)",
                         "|| clipId.isEmpty()", cpp, count=1), qml),
         "explicit seek must refuse a locked track"),
        ((header, cpp.replace(
            "onProjectChanged(ChangeSet::everything());",
            "connect(m_playback, &PlaybackController::positionChanged, this,\n"
            "        &TimelineController::selectedClipChanged);\n"
            "onProjectChanged(ChangeSet::everything());", 1,
        ), qml), "notifier must not be driven"),
    )
    return [f"negative control did not detect: {expected}" for changed, expected in faults
            if changed == source or not any(expected in error for error in verify(*changed))]


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--self-test", action="store_true",
                        help="also run the in-memory fault controls")
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[1]
    try:
        source = tuple((root / item).read_text(encoding="utf-8-sig") for item in FILES)
    except (OSError, UnicodeError) as error:
        print(f"transform navigator: {error}", file=sys.stderr)
        return 1
    errors = verify(*source)
    if not errors and args.self_test:
        errors.extend(check_faults(source))
    for error in errors:
        print(f"transform navigator: {error}", file=sys.stderr)
    if errors:
        return 1
    print("PASS: notifier, visible transform stops, and read-only Inspector seek route.")
    if args.self_test:
        print("PASS: eight in-memory fault controls rejected.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
