# SPDX-License-Identifier: LGPL-2.1-or-later
"""Run gman over every tests/rib scene under one memory tool and one renderer.

The rig runs each *.rib and *.rib.gz file under tests/rib as one gman process,
and each group of tests/memoryrig/groups.txt as one process over several files.
A run passes when gman exits with its expected status and its output carries no
report. The expected status is 0 unless tests/memoryrig/expected.txt says
otherwise. A report is "ERROR: AddressSanitizer", "ERROR: LeakSanitizer",
"runtime error:" or a valgrind "ERROR SUMMARY:" with a nonzero count. A signal,
exit status 99 and a run past 600 seconds each fail the run.

Every run passes -d to gman, and a group run passes -l as well. Each run starts
in a fresh directory under <scratch>/runs holding symlinks named tests and
samples, which point at a copy of tests/rib and samples under <scratch>/tree, so
the checkout is never written. A passing run's directory is deleted and a
failing run's is kept, with its output in output.txt.

--tool asan needs a gman built with -fsanitize=address,undefined and runs it
with halt_on_error and exit status 99 for both sanitizers, and with leak
detection on Linux. --tool valgrind runs gman under memcheck with definite and
indirect leaks counted as errors, and needs valgrind on PATH.

Memcheck reports a fault the first time the faulty code runs, so under valgrind
the rig renders its copy of each scene small: at most 48 pixels on the long side,
one sample per pixel, and one path tracer sample and light sample. A scene that
gman refuses is copied as written. To see where an uninitialised value came
from, run the failing gman command again under valgrind with --track-origins=yes.

Under asan the rig keeps every image at its size and caps at 4 the path tracer
samples a scene asks for.

expected.txt lists exceptions only, one per line:

    <scene> <renderer|*> <asan|valgrind|*> <1|skip>

The scene is relative to tests/rib. Outcome 1 means gman refuses the scene and
names tool *. Outcome skip means the rig does not run it. Text after # is a
comment. The rig refuses a line whose scene does not exist, an unknown renderer,
tool or outcome, and two lines that match one run.

A scene that gman refuses under every renderer runs under the zbuffer alone;
the other renderers neither run it nor list it as skipped.

groups.txt holds one group per line, its scenes in order.

Exit status: 0 when every run passes, 1 when a run fails, 2 on a usage or
configuration error.

Example, from the repository root, after building gman with the debug preset and
-DGMAN_WITH_EXR=ON, which the EXR scenes need:

    python3 tests/memoryrig/memoryrig.py --gman build-debug/gman --tool asan \\
        --renderer zbuffer --scratch build/rig
"""

import argparse
import concurrent.futures
import dataclasses
import fnmatch
import gzip
import os
import pathlib
import re
import shutil
import signal
import subprocess
import sys
import threading
import time

RIG_DIRECTORY = pathlib.Path(__file__).resolve().parent
REPOSITORY = RIG_DIRECTORY.parents[1]
RIB_DIRECTORY = REPOSITORY / "tests" / "rib"
SAMPLES_DIRECTORY = REPOSITORY / "samples"
MANIFEST_FILE = RIG_DIRECTORY / "expected.txt"
GROUPS_FILE = RIG_DIRECTORY / "groups.txt"

HANG_LIMIT_SECONDS = 600
REPORT_EXIT_STATUS = 99
SCENE_SUFFIXES = (".rib", ".rib.gz")
TOOLS = ("asan", "valgrind")
RENDERER_ARGUMENTS = {
    "zbuffer": ("-r", "gmanzbuffer"),
    "raytracer": ("-r", "gmanraytracer"),
    "pathtracer": ("-r", "gmanpathtracer"),
    "radiosity": ("-r", "gmanraytracer", "--radiosity"),
}
REFUSAL_RENDERER = "zbuffer"
OUTCOMES = ("1", "skip")
ANY = "*"

ASAN_PROBE_TEXT = "Available flags for AddressSanitizer"
ASAN_OPTIONS = f"halt_on_error=1:abort_on_error=0:exitcode={REPORT_EXIT_STATUS}"
UBSAN_OPTIONS = f"halt_on_error=1:abort_on_error=0:print_stacktrace=1:exitcode={REPORT_EXIT_STATUS}"
VALGRIND_ARGUMENTS = (
    f"--error-exitcode={REPORT_EXIT_STATUS}",
    "--leak-check=full",
    "--errors-for-leak-kinds=definite,indirect",
    "--show-leak-kinds=definite,indirect",
)

ASAN_PATH_SAMPLES = 4
VALGRIND_LONG_SIDE = 48

FORMAT_REQUEST = re.compile(rb"^([ \t]*Format[ \t]+)(\d+)[ \t]+(\d+)([ \t]+\S+[^\r\n]*)", re.MULTILINE)
PIXEL_SAMPLES_REQUEST = re.compile(rb"^([ \t]*PixelSamples[ \t]+)([\d.]+)[ \t]+([\d.]+)", re.MULTILINE)
PATH_SAMPLES_OPTION = re.compile(
    rb'^([ \t]*Option[ \t]+"pathtracer"[ \t]+"(?:integer )?samples"[ \t]+\[[ \t]*)(\d+)', re.MULTILINE
)
SAMPLE_COUNT_OPTION = re.compile(
    rb'^([ \t]*Option[ \t]+"(?:pathtracer|raytracer)"[ \t]+"(?:integer )?(?:samples|lightsamples)"[ \t]+\[[ \t]*)(\d+)',
    re.MULTILINE,
)
ONE_SAMPLE_REQUESTS = (
    b"PixelSamples 1 1",
    b'Option "pathtracer" "integer samples" [1]',
    b'Option "raytracer" "integer lightsamples" [1]',
)

REPORT_MARKERS = ("ERROR: AddressSanitizer", "ERROR: LeakSanitizer", "runtime error:")
VALGRIND_SUMMARY = re.compile(r"ERROR SUMMARY: (\d+) errors")
REPORT_KINDS = (
    (re.compile(r"ERROR: AddressSanitizer: (\S+)"), "AddressSanitizer {}"),
    (re.compile(r"ERROR: LeakSanitizer: (.+)"), "LeakSanitizer {}"),
    (re.compile(r"runtime error: (.{1,60})"), "UBSan {}"),
    (
        re.compile(
            r"==\d+== (Invalid (?:read|write) of size \d+|Conditional jump or move depends on uninitialised value"
            r"|Use of uninitialised value of size \d+|Invalid free\(\)|Mismatched free\(\))"
        ),
        "valgrind {}",
    ),
    (
        re.compile(r"==\d+== [\d,]+ (?:\([\d,]+ direct\) )?bytes in [\d,]+ blocks are (definitely|indirectly) lost"),
        "valgrind {} lost",
    ),
)
MAXIMUM_KINDS = 3

EXCERPT_LINE_LIMIT = 400
EXCERPT_HEAD_LINES = 20
EXCERPT_TAIL_LINES = 200
EXCERPT_KEEP = re.compile(r"ERROR: (?:Address|Leak)Sanitizer|runtime error:|^==\d+==")

PRINT_LOCK = threading.Lock()


class RigError(Exception):
    pass


@dataclasses.dataclass(frozen=True)
class Run:
    number: int
    name: str
    scenes: tuple
    expected: int
    grouped: bool


@dataclasses.dataclass(frozen=True)
class Setup:
    gman: pathlib.Path
    tool: str
    renderer: str
    prefix: tuple
    environment: dict
    tree: pathlib.Path
    runs: pathlib.Path


@dataclasses.dataclass(frozen=True)
class Result:
    run: Run
    status: object
    seconds: float
    problems: tuple
    output: str


def emit(text):
    with PRINT_LOCK:
        print(text, flush=True)


def discover_scenes():
    names = [
        path.relative_to(RIB_DIRECTORY).as_posix()
        for path in RIB_DIRECTORY.rglob("*")
        if path.is_file() and path.name.endswith(SCENE_SUFFIXES)
    ]
    return sorted(names)


def data_lines(path):
    for number, raw in enumerate(path.read_text().splitlines(), 1):
        words = raw.split("#", 1)[0].split()
        if words:
            yield number, words


def read_manifest(path, scenes):
    known = set(scenes)
    entries = {}
    for number, words in data_lines(path):
        place = f"{path.name}:{number}"
        if len(words) != 4:
            raise RigError(f"{place}: expected <scene> <renderer> <tool> <outcome>")
        scene, renderer, tool, outcome = words
        if scene not in known:
            raise RigError(f"{place}: no scene {scene}")
        if renderer != ANY and renderer not in RENDERER_ARGUMENTS:
            raise RigError(f"{place}: unknown renderer {renderer}")
        if tool != ANY and tool not in TOOLS:
            raise RigError(f"{place}: unknown tool {tool}")
        if outcome not in OUTCOMES:
            raise RigError(f"{place}: unknown outcome {outcome}")
        if outcome == "1" and tool != ANY:
            raise RigError(f"{place}: outcome 1 names tool {ANY}")
        for each_renderer in RENDERER_ARGUMENTS if renderer == ANY else (renderer,):
            for each_tool in TOOLS if tool == ANY else (tool,):
                key = (scene, each_renderer, each_tool)
                if key in entries:
                    raise RigError(f"{place}: two lines match {scene} {each_renderer} {each_tool}")
                entries[key] = outcome
    return entries


def read_groups(path, scenes):
    known = set(scenes)
    groups = []
    seen = {}
    for number, words in data_lines(path):
        place = f"{path.name}:{number}"
        for scene in words:
            if scene not in known:
                raise RigError(f"{place}: no scene {scene}")
            if scene in seen:
                raise RigError(f"{place}: {scene} is also in group {seen[scene]}")
            seen[scene] = len(groups) + 1
        groups.append(tuple(words))
    return groups


def plan_runs(scenes, groups, manifest, renderer, tool, patterns):
    runs = []
    skipped = []

    def outcome(scene):
        return manifest.get((scene, renderer, tool), "0")

    def wanted(name):
        return not patterns or any(fnmatch.fnmatchcase(name, pattern) for pattern in patterns)

    for index, members in enumerate(groups, 1):
        name = f"group{index}"
        live = tuple(scene for scene in members if outcome(scene) != "skip")
        if not wanted(name):
            continue
        if not live:
            skipped.append(name)
            continue
        expected = 1 if any(outcome(scene) == "1" for scene in live) else 0
        runs.append(Run(len(runs), name, live, expected, True))

    def refused_by_all(scene):
        return all(manifest.get((scene, each, tool)) == "1" for each in RENDERER_ARGUMENTS)

    for scene in scenes:
        if not wanted(scene) or (renderer != REFUSAL_RENDERER and refused_by_all(scene)):
            continue
        if outcome(scene) == "skip":
            skipped.append(scene)
            continue
        runs.append(Run(len(runs), scene, (scene,), 1 if outcome(scene) == "1" else 0, False))
    return runs, skipped


def base_environment(gman):
    environment = dict(os.environ)
    environment.pop("GMAN_RADIOSITY", None)
    environment["LD_LIBRARY_PATH"] = str(gman.parent)
    environment["DYLD_LIBRARY_PATH"] = str(gman.parent)
    return environment


def tool_environment(tool, gman):
    environment = base_environment(gman)
    if tool == "asan":
        leaks = ":detect_leaks=1" if sys.platform.startswith("linux") else ""
        environment["ASAN_OPTIONS"] = ASAN_OPTIONS + leaks
        environment["UBSAN_OPTIONS"] = UBSAN_OPTIONS
    return environment


def tool_prefix(tool, gman):
    if tool == "valgrind":
        valgrind = shutil.which("valgrind")
        if valgrind is None:
            raise RigError("--tool valgrind needs valgrind on PATH")
        return (valgrind,) + VALGRIND_ARGUMENTS
    environment = base_environment(gman)
    environment["ASAN_OPTIONS"] = "help=1"
    probe = subprocess.run(
        [str(gman), "--version"],
        env=environment,
        stdin=subprocess.DEVNULL,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        errors="replace",
        check=False,
    )
    if ASAN_PROBE_TEXT not in probe.stdout:
        raise RigError(f"{gman} is not built with AddressSanitizer; --tool asan would pass every run and prove nothing")
    return ()


def small_format(match):
    width, height = int(match.group(2)), int(match.group(3))
    longest = max(width, height)
    if min(width, height) > 0 and longest > VALGRIND_LONG_SIDE:
        width = max(1, round(width * VALGRIND_LONG_SIDE / longest))
        height = max(1, round(height * VALGRIND_LONG_SIDE / longest))
    head = match.group(1) + b"%d %d" % (width, height) + match.group(4)
    return b"\n".join((head, *ONE_SAMPLE_REQUESTS))


def one_pixel_sample(match):
    if float(match.group(2)) > 1 or float(match.group(3)) > 1:
        return match.group(1) + b"1 1"
    return match.group(0)


def one_sample(match):
    if int(match.group(2)) > 1:
        return match.group(1) + b"1"
    return match.group(0)


def capped_path_samples(match):
    if int(match.group(2)) > ASAN_PATH_SAMPLES:
        return match.group(1) + b"%d" % ASAN_PATH_SAMPLES
    return match.group(0)


def cap_scene(text):
    return PATH_SAMPLES_OPTION.sub(capped_path_samples, text)


def shrink_scene(text):
    text = PIXEL_SAMPLES_REQUEST.sub(one_pixel_sample, text)
    text = SAMPLE_COUNT_OPTION.sub(one_sample, text)
    return FORMAT_REQUEST.sub(small_format, text)


def rewrite_scenes(directory, scenes, rewrite):
    for scene in scenes:
        path = directory / scene
        written = path.read_bytes()
        compressed = scene.endswith(".gz")
        text = gzip.decompress(written) if compressed else written
        rewritten = rewrite(text)
        if rewritten != text:
            path.write_bytes(gzip.compress(rewritten) if compressed else rewritten)


def prepare_scratch(scratch):
    tree = scratch / "tree"
    runs = scratch / "runs"
    for stale in (tree, runs):
        if stale.exists():
            shutil.rmtree(stale)
    shutil.copytree(RIB_DIRECTORY, tree / "tests" / "rib")
    shutil.copytree(SAMPLES_DIRECTORY, tree / "samples")
    runs.mkdir(parents=True)
    return tree, runs


def report_kinds(text):
    kinds = []
    for pattern, template in REPORT_KINDS:
        for match in pattern.finditer(text):
            kind = template.format(match.group(1))
            if kind not in kinds:
                kinds.append(kind)
    return kinds[:MAXIMUM_KINDS]


def reports_in(text, tool):
    problems = []
    if any(marker in text for marker in REPORT_MARKERS):
        problems.append("report: " + ", ".join(report_kinds(text) or ["sanitizer"]))
    if tool == "valgrind":
        counts = [int(count) for count in VALGRIND_SUMMARY.findall(text)]
        if any(counts):
            problems.append("report: " + ", ".join(report_kinds(text) or ["valgrind"]))
    return problems


def judge(run, status, hung, text, tool):
    problems = []
    if hung:
        problems.append(f"no exit within {HANG_LIMIT_SECONDS} s")
    elif status < 0:
        problems.append(f"killed by {signal.Signals(-status).name}")
    elif status != run.expected:
        problems.append(f"exit {status}, expected {run.expected}")
    problems.extend(reports_in(text, tool))
    if tool == "valgrind" and not hung and status >= 0 and not VALGRIND_SUMMARY.search(text):
        problems.append("no valgrind ERROR SUMMARY")
    return tuple(problems)


def excerpt(text):
    lines = text.splitlines()
    if len(lines) <= EXCERPT_LINE_LIMIT:
        return lines
    keep = set(range(EXCERPT_HEAD_LINES))
    keep.update(range(len(lines) - EXCERPT_TAIL_LINES, len(lines)))
    keep.update(index for index, line in enumerate(lines) if EXCERPT_KEEP.search(line))
    shown = []
    previous = -1
    for index in sorted(keep):
        if index != previous + 1:
            shown.append(f"... {index - previous - 1} lines omitted, see output.txt in the run directory ...")
        shown.append(lines[index])
        previous = index
    return shown


def execute(setup, run):
    directory = setup.runs / f"{run.number:04d}-{re.sub(r'[^A-Za-z0-9_.-]', '_', run.name)}"
    directory.mkdir()
    os.symlink(setup.tree / "tests", directory / "tests")
    os.symlink(setup.tree / "samples", directory / "samples")
    command = [*setup.prefix, str(setup.gman), *RENDERER_ARGUMENTS[setup.renderer], "-d"]
    if run.grouped:
        command.append("-l")
    command.extend(f"tests/rib/{scene}" for scene in run.scenes)

    output_file = directory / "output.txt"
    hung = False
    started = time.monotonic()
    with output_file.open("wb") as sink:
        process = subprocess.Popen(
            command,
            cwd=directory,
            env=setup.environment,
            stdin=subprocess.DEVNULL,
            stdout=sink,
            stderr=subprocess.STDOUT,
        )
        try:
            status = process.wait(timeout=HANG_LIMIT_SECONDS)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait()
            hung = True
            status = None
    seconds = time.monotonic() - started

    text = output_file.read_text(errors="replace")
    problems = judge(run, status, hung, text, setup.tool)
    result = Result(run, status, seconds, problems, text)
    announce(setup, result)
    if not problems:
        shutil.rmtree(directory)
    return result


def describe_status(status):
    if status is None:
        return "hung"
    if status < 0:
        return f"signal={-status}"
    return f"exit={status}"


def announce(setup, result):
    label = "FAIL" if result.problems else "PASS"
    line = (
        f"{label} {setup.tool} {setup.renderer} {result.run.name} "
        f"{describe_status(result.status)} {result.seconds:.1f}s"
    )
    if result.problems:
        line += "  " + "; ".join(result.problems)
    with PRINT_LOCK:
        print(line, flush=True)
        if result.problems:
            print("\n".join(f"    | {text}" for text in excerpt(result.output)), flush=True)


def summarize(setup, results, skipped, elapsed):
    failed = [result for result in results if result.problems]
    slowest = max(results, key=lambda result: result.seconds, default=None)
    emit(
        f"summary: tool={setup.tool} renderer={setup.renderer} runs={len(results)} passed={len(results) - len(failed)} "
        f"failed={len(failed)} skipped={len(skipped)} wall={elapsed:.1f}s"
    )
    if slowest is not None:
        emit(f"slowest: {slowest.run.name} {slowest.seconds:.1f}s")
    for result in failed:
        emit(f"failed: {setup.tool} {setup.renderer} {result.run.name}")
    return 1 if failed else 0


def run_rig(options):
    gman = pathlib.Path(options.gman).resolve()
    if not (gman.is_file() and os.access(gman, os.X_OK)):
        raise RigError(f"{options.gman} is not an executable file")
    prefix = tool_prefix(options.tool, gman)
    scenes = discover_scenes()
    manifest = read_manifest(MANIFEST_FILE, scenes)
    groups = read_groups(GROUPS_FILE, scenes)
    runs, skipped = plan_runs(scenes, groups, manifest, options.renderer, options.tool, options.only)
    if not runs:
        raise RigError("no run matches")

    scratch = pathlib.Path(options.scratch).resolve()
    scratch.mkdir(parents=True, exist_ok=True)
    tree, runs_directory = prepare_scratch(scratch)
    refused = {scene for (scene, _, _), outcome in manifest.items() if outcome == "1"}
    rewrite = shrink_scene if options.tool == "valgrind" else cap_scene
    rewrite_scenes(tree / "tests" / "rib", [scene for scene in scenes if scene not in refused], rewrite)
    environment = tool_environment(options.tool, gman)
    setup = Setup(gman, options.tool, options.renderer, prefix, environment, tree, runs_directory)

    emit(
        f"memoryrig: tool={options.tool} renderer={options.renderer} gman={gman} jobs={options.jobs} "
        f"runs={len(runs)} skipped={len(skipped)}"
    )
    for name in skipped:
        emit(f"SKIP {options.tool} {options.renderer} {name}")

    started = time.monotonic()
    executor = concurrent.futures.ThreadPoolExecutor(max_workers=options.jobs)
    futures = [executor.submit(execute, setup, run) for run in runs]
    try:
        results = [future.result() for future in futures]
    except BaseException:
        executor.shutdown(wait=True, cancel_futures=True)
        raise
    executor.shutdown()
    return summarize(setup, results, skipped, time.monotonic() - started)


def positive_integer(text):
    value = int(text)
    if value < 1:
        raise argparse.ArgumentTypeError("must be at least 1")
    return value


def parse_arguments(argv):
    parser = argparse.ArgumentParser(
        prog="memoryrig.py",
        description=__doc__,
        formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    parser.add_argument(
        "--gman", required=True, metavar="PATH", help="the gman binary; its directory holds the plugins"
    )
    parser.add_argument("--tool", required=True, choices=TOOLS, help="the memory tool each run goes under")
    parser.add_argument(
        "--renderer", required=True, choices=tuple(RENDERER_ARGUMENTS), help="the renderer each run uses"
    )
    parser.add_argument(
        "--scratch", required=True, metavar="DIR", help="where the rig copies the scenes and runs gman"
    )
    parser.add_argument("--jobs", type=positive_integer, default=1, metavar="N", help="processes in flight (default 1)")
    parser.add_argument(
        "--only",
        action="append",
        default=[],
        metavar="PATTERN",
        help="run only scenes whose path, or groups whose name, matches this glob; repeatable",
    )
    return parser.parse_args(argv)


def main(argv=None):
    options = parse_arguments(argv)
    try:
        return run_rig(options)
    except RigError as error:
        print(f"memoryrig: error: {error}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
