"""CLI and server contract tests against the real executable and models."""
import base64
import json
import os
from pathlib import Path
import platform
import re
import shutil
import subprocess
import tempfile
import threading
import time
import unittest


ROOT = Path(__file__).resolve().parents[1]
CORPUS = ROOT / "tests/corpus"
CONFIG = json.loads((ROOT / "template.json").read_text(encoding="utf-8"))
MODELS = ROOT / "component" / CONFIG["repository"] / "Resources/models"
EXPECTED = json.loads((CORPUS / "expected.json").read_text(encoding="utf-8"))["images"]
VERSION = b'{"protocol":1,"version":"21.0.2"}\n'
# macOS x86_64 ships an identifying stub; see DESIGN.md section 2.
STUB = platform.system() == "Darwin" and platform.machine() == "x86_64"
SCORE_TOLERANCE = 0.05
scratch = None
executable = None


def remove(folder):
    """Windows releases the executable shortly after its last process has ended."""
    for remaining in reversed(range(20)):
        try:
            return folder.cleanup()
        except PermissionError:
            if not remaining:
                raise
            time.sleep(0.5)


def setUpModule():
    """Build the CLI from a copy of its sources, in a path with spaces and Japanese."""
    global scratch, executable
    selected = os.environ.get("TEST_CLI_LANGUAGE")
    if selected not in (None, "none", "cpp"):
        raise RuntimeError("TEST_CLI_LANGUAGE must be none or cpp")
    if selected == "none":
        raise unittest.SkipTest("CLI toolchains disabled by TEST_CLI_LANGUAGE=none")
    if not STUB and not (MODELS / "models.json").is_file():
        raise RuntimeError("models are missing; run scripts/fetch_models.py")
    folder = tempfile.TemporaryDirectory(prefix=".cli-test 日本語 ", dir=Path(__file__).parent)
    unittest.addModuleCleanup(remove, folder)
    scratch = Path(folder.name)
    name = CONFIG["cli"] + (".exe" if os.name == "nt" else "")
    executable = scratch / "bin with spaces" / name
    executable.parent.mkdir()
    prebuilt = os.environ.get("PADDLE_OCR_TEST_CLI")  # local iteration only; CI always builds
    if prebuilt:
        shutil.copy2(prebuilt, executable)
        return
    with tempfile.TemporaryDirectory(prefix="paddle-ocr-build-") as temporary:
        source, build = Path(temporary) / "source", Path(temporary) / "build"
        shutil.copytree(ROOT / "cli", source)
        sdk = os.environ.get("PADDLE_OCR_SDK", str(ROOT / "build/sdk"))
        for command in (["cmake", "-S", str(source), "-B", str(build), "-DCMAKE_BUILD_TYPE=Release",
                         "-DBUILD_TESTING=OFF", "-DPADDLE_OCR_SDK=" + sdk,
                         *(["-A", "x64"] if os.name == "nt" else [])],
                        ["cmake", "--build", str(build), "--config", "Release", "--parallel"]):
            result = subprocess.run(command, capture_output=True, timeout=900)
            if result.returncode:
                raise RuntimeError("build failed: " + (result.stdout + result.stderr).decode("utf-8", "replace"))
        built = next(path for path in (build / name, build / "Release" / name) if path.is_file())
        shutil.copy2(built, executable)


def run(*arguments, stdin=b"", models=True, cwd=None):
    extra = ["--model-dir", str(MODELS)] if models else []
    return subprocess.run([str(executable), *map(os.fspath, arguments), *extra],
                          input=stdin, capture_output=True, timeout=120, cwd=cwd)


def imported_libraries(path):
    """DLL names in the import and delay-import tables of an x64 PE file."""
    data = Path(path).read_bytes()
    word = lambda offset, size=4: int.from_bytes(data[offset:offset + size], "little")
    pe = word(0x3C)
    if data[pe:pe + 4] != b"PE\0\0" or word(pe + 24, 2) != 0x20B:
        raise ValueError("not an x64 PE file")
    first = pe + 24 + word(pe + 20, 2)
    sections = [(word(o + 12), word(o + 16), word(o + 20))
                for o in range(first, first + 40 * word(pe + 6, 2), 40)]

    def locate(address):
        return next(address - start + raw for start, size, raw in sections if start <= address < start + size)

    names = set()
    for directory, size, field in ((1, 20, 12), (13, 32, 4)):
        table = word(pe + 24 + 112 + 8 * directory)
        entry = locate(table) if table else None
        while entry is not None and word(entry + field):
            name = locate(word(entry + field))
            names.add(data[name:data.index(b"\0", name)].decode("ascii").lower())
            entry += size
    return names


def intersection_over_union(first, second):
    """Axis-aligned IoU; fixture text is horizontal."""
    def bounds(box):
        xs, ys = [p[0] for p in box], [p[1] for p in box]
        return min(xs), min(ys), max(xs), max(ys)
    a, b = bounds(first), bounds(second)
    width = min(a[2], b[2]) - max(a[0], b[0])
    height = min(a[3], b[3]) - max(a[1], b[1])
    if width <= 0 or height <= 0:
        return 0.0
    shared = width * height
    return shared / ((a[2] - a[0]) * (a[3] - a[1]) + (b[2] - b[0]) * (b[3] - b[1]) - shared)


class Server:
    running = []

    def __init__(self, *arguments):
        self.process = subprocess.Popen(
            [str(executable), "serve", "--protocol", "stdio", "--model-dir", str(MODELS), *arguments],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        self.stderr = b""
        self.drain = threading.Thread(target=self._drain, daemon=True)
        self.drain.start()
        self.watchdog = threading.Timer(300, self.process.kill)
        self.watchdog.start()
        self.running.append(self)
        try:
            self.ready = self.read()
        except BaseException as error:
            self.stop()
            if self.stderr:
                raise AssertionError(f"{error}: {self.stderr!r}") from error
            raise

    def stop(self):
        """Kill: a process left running keeps its executable locked on Windows."""
        self.running.remove(self)
        self.process.kill()
        self.process.wait(60)
        self.watchdog.cancel()
        self.drain.join(10)
        for stream in (self.process.stdin, self.process.stdout, self.process.stderr):
            try:
                stream.close()
            except OSError:
                pass  # unsent input of a server that is gone

    def _drain(self):
        self.stderr = self.process.stderr.read()

    def write(self, data):
        self.process.stdin.write(data)
        self.process.stdin.flush()

    def send(self, value):
        self.write(json.dumps(value).encode() + b"\n")

    def read(self):
        line = self.process.stdout.readline()
        if not line.endswith(b"\n"):
            raise AssertionError(f"server stopped: {line!r}")
        return json.loads(line)

    def ask(self, **fields):
        self.send({"protocol": 1, "id": 1, **fields})
        return self.read()

    def close(self):
        """EOF; returns (exit code, unread stdout)."""
        self.process.stdin.close()
        rest = self.process.stdout.read()
        code = self.process.wait(60)
        self.watchdog.cancel()
        self.drain.join(10)
        self.process.stdout.close()
        self.process.stderr.close()
        self.running.remove(self)
        return code, rest


class CliCase(unittest.TestCase):
    maxDiff = None

    def value(self, result):
        self.assertEqual((result.returncode, result.stderr), (0, b""))
        self.assertTrue(result.stdout.endswith(b"\n"))
        self.assertEqual(result.stdout.count(b"\n"), 1)
        response = json.loads(result.stdout)
        self.assertEqual((response["protocol"], response["ok"]), (1, True))
        return response["value"]

    def fails(self, result, status, code):
        self.assertEqual((result.returncode, result.stdout), (status, b""), result.stderr)
        response = json.loads(result.stderr)
        self.assertEqual((response["protocol"], response["ok"]), (1, False))
        self.assertEqual(response["error"]["code"], code)
        self.assertEqual(set(response["error"]), {"code", "message", "details"})
        return response["error"]

    def matches_golden(self, name, value):
        expected = EXPECTED[name]
        self.assertEqual({key: value[key] for key in ("width", "height", "text")},
                         {key: expected[key] for key in ("width", "height", "text")})
        self.assertEqual([line["text"] for line in value["lines"]], [line["text"] for line in expected["lines"]])
        for line, golden in zip(value["lines"], expected["lines"]):
            self.assertEqual(set(line), {"text", "score", "detScore", "angle", "box"})
            self.assertGreaterEqual(intersection_over_union(line["box"], golden["box"]), 0.8, line)
            self.assertAlmostEqual(line["score"], golden["score"], delta=SCORE_TOLERANCE)
            self.assertEqual(line["angle"], golden["angle"])
            self.assertTrue(0 < line["detScore"] <= 1)


class Grammar(CliCase):
    """Needs no model, so it also holds for the macOS x86_64 stub."""

    def test_version(self):
        result = run("--version", models=False)
        self.assertEqual((result.returncode, result.stdout, result.stderr), (0, VERSION, b""))

    def test_needs_only_the_operating_system(self):
        """The inference engine and the C++ runtime are linked statically."""
        if os.name == "nt":
            system = re.compile(r"(kernel32|user32|gdi32|advapi32|shell32|shlwapi|ole32|oleaut32|ws2_32|iphlpapi|"
                                r"userenv|psapi|dbghelp|bcrypt|bcryptprimitives|crypt32|rpcrt4|ntdll|api-ms-win-core-[a-z0-9-]+)\.dll")
            libraries = imported_libraries(executable)
            # The signing service accepts files up to this size.
            self.assertLessEqual(executable.stat().st_size, 128 * 1024 * 1024)
        else:
            system = re.compile(r"(/usr/lib/|/System/Library/).+")
            output = subprocess.run(["otool", "-L", executable], capture_output=True, text=True, check=True).stdout
            libraries = {line.split(" (")[0].strip() for line in output.splitlines()[1:]}
        self.assertTrue(libraries)
        self.assertEqual([name for name in sorted(libraries) if not system.fullmatch(name)], [])

    def test_help(self):
        result = run("--help", models=False)
        self.assertEqual((result.returncode, result.stderr), (0, b""))
        self.assertTrue(result.stdout.startswith(b"Usage:"))

    def test_invalid_arguments(self):
        for arguments in ([], [""], ["--unknown"], ["a.png", "--model"], ["a.png", "--model", "large"],
                          ["a.png", "--to", "xml"], ["a.png", "--to", "json", "--to", "json"],
                          ["a.png", "b.png"], ["--version", "extra"], ["serve", "a.png"],
                          ["https://example.com/a.png"], ["--request", "relative.json"],
                          ["a.png", "--orientation", "--no-orientation"], ["detect", "a.png", "--to", "text"]):
            with self.subTest(arguments=arguments):
                self.fails(run(*arguments, models=False), 2, "invalid_arguments")
        self.fails(run("a.png", "--det-thresh", "1.5", models=False), 2, "invalid_options")

    @unittest.skipUnless(os.name == "posix", "raw byte arguments require POSIX")
    def test_malformed_utf8(self):
        self.fails(run(b"\xff.png", models=False), 2, "invalid_arguments")

    def test_capabilities_without_models(self):
        value = self.value(run("--capabilities", models=False))
        self.assertEqual(list(value), ["version", "target", "supported", "engine", "models", "methods",
                                       "formats", "limits", "options"])
        self.assertEqual((value["models"], value["supported"]), ([], not STUB))

    @unittest.skipUnless(STUB, "only the macOS x86_64 slice lacks inference")
    def test_stub_refuses(self):
        for arguments in (["a.png"], ["serve"]):
            self.fails(run(*arguments, models=False), 3, "unsupported_target")


@unittest.skipIf(STUB, "no inference on macOS x86_64")
class OneShot(CliCase):
    def test_capabilities(self):
        value = self.value(run("--capabilities", "--verify"))
        self.assertEqual([m["tier"] for m in value["models"]], ["tiny", "small", "medium"])
        self.assertEqual([m["japanese"] for m in value["models"]], [False, True, True])
        self.assertEqual([len(m["languages"]) for m in value["models"]], [49, 50, 50])
        self.assertEqual([m["tier"] for m in value["verified"]["models"]], ["tiny", "small", "medium"])
        self.assertEqual(value["engine"]["linkage"], "static")
        self.assertEqual(value["options"]["detLimitSide"], {"type": "integer", "default": 1536,
                                                            "minimum": 64, "maximum": 4000})

    def test_every_tier_loads(self):
        for tier in ("tiny", "small", "medium"):
            with self.subTest(tier=tier):
                value = self.value(run(CORPUS / "single-line.png", "--model", tier, "--to", "json"))
                self.assertEqual(value["text"].replace(" ", ""), "InvoiceNo.2025-0417")

    def test_text_is_the_default(self):
        result = run(CORPUS / "receipt-ja.png")
        self.assertEqual((result.returncode, result.stderr), (0, b""))
        self.assertEqual(result.stdout.decode(), EXPECTED["receipt-ja.png"]["text"] + "\n")
        blank = run(CORPUS / "blank.png")
        self.assertEqual((blank.returncode, blank.stdout, blank.stderr), (0, b"", b""))

    def test_stdin_equals_file(self):
        path = CORPUS / "mixed-ja-en.png"
        first, second = (self.value(result) for result in (
            run(path, "--to", "json"), run("-", "--to", "jsonl", stdin=path.read_bytes())))
        for value in (first, second):
            value.pop("elapsedMs")
        self.assertEqual(first, second)

    def test_thread_count_does_not_change_the_result(self):
        first, second = (self.value(run(CORPUS / "receipt-ja.png", "--to", "json", "--threads", count))
                         for count in ("1", "5"))
        first.pop("elapsedMs"), second.pop("elapsedMs")
        self.assertEqual(first, second)

    def test_detect_and_recognize(self):
        value = self.value(run("detect", CORPUS / "letter-en.png"))
        self.assertEqual(list(value), ["width", "height", "lines", "elapsedMs"])
        self.assertEqual(len(value["lines"]), 7)
        self.assertEqual(set(value["lines"][0]), {"detScore", "box"})
        value = self.value(run("recognize", CORPUS / "single-line.png", "--to", "json"))
        self.assertEqual(value["text"], "Invoice No. 2025-0417")
        self.assertEqual((value["lines"][0]["detScore"], value["lines"][0]["box"]),
                         (None, [[0, 0], [619, 0], [619, 59], [0, 59]]))

    def test_orientation(self):
        value = self.value(run(CORPUS / "rotated-180.png", "--to", "json", "--no-orientation"))
        self.assertNotEqual(value["text"], EXPECTED["rotated-180.png"]["text"])
        self.assertTrue(all(line["angle"] is None for line in value["lines"]))

    def test_bad_images(self):
        png = (CORPUS / "single-line.png").read_bytes()
        jpeg = (CORPUS / "exif-rotated.jpg").read_bytes()
        huge = png[:16] + (60000).to_bytes(4, "big") * 2 + png[24:]
        for name, data in {"empty": b"", "text": b"not an image", "gif": b"GIF89a" + bytes(50), "pdf": b"%PDF-1.7\n",
                           "png truncated": png[: len(png) // 2], "jpeg truncated": jpeg[: len(jpeg) // 2],
                           "png corrupt": png[:60] + bytes(len(png) - 80) + png[-20:],
                           "oversized dimensions": huge}.items():
            with self.subTest(image=name):
                self.fails(run("-", stdin=data), 1, "decode_failed")
        big = scratch / "big.png"
        with open(big, "wb") as stream:
            stream.truncate(64 * 1024 * 1024 + 1)
        self.fails(run(big), 1, "decode_failed")
        big.unlink()
        self.fails(run(scratch / "missing.png"), 1, "io_failed")

    def test_unusual_paths(self):
        names = ["スキャン 1.png", "it's & $(x) %PATH% 'q'.png", "-dash.png"]
        if os.name == "posix":
            names += ['double " quote.png', "back\\slash.png", "new\nline.png"]
        for name in names:
            with self.subTest(name=name):
                path = scratch / name
                shutil.copy(CORPUS / "single-line.png", path)
                self.assertEqual(run(path).stdout, b"Invoice No. 2025-0417\n")
                path.unlink()
        shutil.copy(CORPUS / "single-line.png", scratch / "-dash.png")
        self.assertEqual(run("--model", "small", "--model-dir", MODELS, "--", "-dash.png",
                             models=False, cwd=scratch).stdout, b"Invoice No. 2025-0417\n")
        (scratch / "-dash.png").unlink()

    def test_models_beside_a_unicode_install_path(self):
        copy = scratch / "bin with spaces/models"
        shutil.copytree(MODELS, copy, ignore=shutil.ignore_patterns("*medium*", "*tiny*"))
        manifest = json.loads((copy / "models.json").read_text(encoding="utf-8"))
        manifest["models"] = [m for m in manifest["models"] if m["tier"] == "small"]
        (copy / "models.json").write_text(json.dumps(manifest))
        try:
            self.assertEqual(run(CORPUS / "single-line.png", models=False).stdout, b"Invoice No. 2025-0417\n")
            self.fails(run("a.png", "--model", "medium", models=False), 1, "model_missing")
            target = copy / "PP-OCRv6_small/rec/dict.txt"
            data = bytearray(target.read_bytes())
            data[0] ^= 1
            target.write_bytes(data)
            self.assertEqual(self.fails(run("verify", models=False), 1, "model_integrity_failed")["details"],
                             {"path": "PP-OCRv6_small/rec/dict.txt"})
            target.write_bytes(data[:-1])
            self.fails(run(CORPUS / "single-line.png", models=False), 1, "model_integrity_failed")
        finally:
            shutil.rmtree(copy)
        self.fails(run("serve", "--model-dir", scratch, models=False), 1, "model_missing")

    def test_output_file(self):
        output = scratch / "結果.json"
        result = run(CORPUS / "single-line.png", "--to", "json", "-o", output)
        self.assertEqual((result.returncode, result.stdout, result.stderr), (0, b"", b""))
        self.assertEqual(json.loads(output.read_text(encoding="utf-8"))["value"]["text"], "Invoice No. 2025-0417")
        output.unlink()
        self.fails(run(CORPUS / "single-line.png", "-o", scratch / "no/such/folder.txt"), 1, "io_failed")

    def test_request_file(self):
        request = scratch / "request.json"
        base = {"protocol": 1, "id": "a", "method": "recognize", "input": {"path": str(CORPUS / "single-line.png")}}
        request.write_text(json.dumps(base), encoding="utf-8")
        result = run("--request", request, "--to", "json")
        self.assertEqual(json.loads(result.stdout)["id"], "a")
        for change in ({"modelDir": "/x"}, {"input": {"path": "relative.png"}}, {"input": {}}, {"protocol": 2}):
            request.write_text(json.dumps({**base, **change}), encoding="utf-8")
            self.fails(run("--request", request), 2, "invalid_request")
        request.write_text(json.dumps({**base, "options": {"modelDir": "/x"}}), encoding="utf-8")
        self.fails(run("--request", request), 2, "invalid_options")
        request.unlink()

    def test_directory(self):
        folder = scratch / "batch"
        (folder / "sub").mkdir(parents=True)
        shutil.copy(CORPUS / "single-line.png", folder / "b.png")
        shutil.copy(CORPUS / "single-line.png", folder / "sub/c.PNG")
        (folder / "a.png").write_bytes(b"broken")
        (folder / "notes.txt").write_text("ignored")
        try:
            result = run(folder)
            self.assertEqual((result.returncode, result.stderr), (10, b""))
            records = [json.loads(line) for line in result.stdout.splitlines()]
            self.assertEqual([(r["path"], r["ok"]) for r in records], [("a.png", False), ("b.png", True)])
            self.assertEqual(records[0]["error"]["code"], "decode_failed")

            result = run(folder, "--recursive", "--to", "json")
            summary = json.loads(result.stdout)
            self.assertEqual([summary[key] for key in ("ok", "total", "processed", "failed")], [False, 3, 3, 1])
            self.assertEqual([r["path"] for r in summary["results"]], ["a.png", "b.png", "sub/c.PNG"])

            result = run(folder, "--recursive", "--fail-fast")
            self.assertEqual((result.returncode, len(result.stdout.splitlines())), (1, 1))

            (folder / "a.png").unlink()
            output = scratch / "out"
            result = run(folder, "--recursive", "--to", "text", "--output-dir", output)
            self.assertEqual(result.returncode, 0, result.stdout)
            self.assertEqual((output / "sub/c.PNG.txt").read_bytes(), b"Invoice No. 2025-0417\n")
            result = run(folder, "--recursive", "--to", "text", "--output-dir", output)
            self.assertEqual(result.returncode, 1)
            self.assertEqual({json.loads(l)["error"]["code"] for l in result.stdout.splitlines()}, {"io_failed"})
            self.assertEqual(run(folder, "--recursive", "--to", "text", "--output-dir", output,
                                 "--overwrite").returncode, 0)
            shutil.rmtree(output)
            self.fails(run(folder, "--to", "text"), 2, "invalid_arguments")
        finally:
            shutil.rmtree(folder)

    def test_logs_stay_on_stderr(self):
        environment = {**os.environ, "GLOG_v": "4", "FLAGS_print_ir": "1", "GLOG_logtostderr": "0"}
        result = subprocess.run([str(executable), str(CORPUS / "single-line.png"), "--model-dir", str(MODELS),
                                 "--log-level", "debug"], capture_output=True, timeout=60, env=environment)
        self.assertEqual(result.stdout, b"Invoice No. 2025-0417\n")
        self.assertIn(b"[info] ocr: 1 lines", result.stderr)
        self.assertNotIn(b"Invoice", result.stderr)
        self.assertNotIn(b"single-line", result.stderr)


@unittest.skipIf(STUB, "no inference on macOS x86_64")
class ServerProtocol(CliCase):
    def tearDown(self):
        for server in list(Server.running):  # left behind by a failed test
            server.stop()

    def test_golden_corpus(self):
        server = Server()
        self.assertEqual([server.ready[k] for k in ("protocol", "event", "model")], [1, "ready", "small"])
        self.assertTrue(server.ready["capabilities"]["supported"])
        # Pipelined on purpose: replies keep request order and ids.
        for index, name in enumerate(EXPECTED):
            server.send({"protocol": 1, "id": index, "method": "ocr", "input": {"path": str(CORPUS / name)}})
        for index, name in enumerate(EXPECTED):
            with self.subTest(image=name):
                reply = server.read()
                self.assertEqual((reply["id"], reply["ok"]), (index, True), reply)
                self.matches_golden(name, reply["value"])
        self.assertEqual(server.ask(method="ping")["value"], {"status": "ready", "requests": len(EXPECTED)})
        self.assertEqual(server.close(), (0, b""))
        self.assertEqual(server.stderr, b"")

    def test_requests_and_recovery(self):
        path = str(CORPUS / "single-line.png")
        encoded = base64.b64encode((CORPUS / "single-line.png").read_bytes()).decode()
        server = Server("--rec-score-thresh", "0.1")
        first = server.ask(method="ocr", input={"path": path})["value"]
        second = server.ask(method="ocr", input={"base64": encoded}, output="json")["value"]
        first.pop("elapsedMs"), second.pop("elapsedMs")
        self.assertEqual(first, second)
        failures = [
            (b"nonsense", None, "invalid_request"), (b"[]", None, "invalid_request"), (b"", None, "invalid_request"),
            (b'{"protocol":1,"method":"ping"}', None, "invalid_request"),
            (b'{"protocol":1,"id":7,"method":"fly"}', 7, "invalid_request"),
            (b'{"protocol":2,"id":7,"method":"ping"}', 7, "invalid_request"),
            (b'{"protocol":1,"id":"x","method":"ocr"}', "x", "invalid_request"),
        ]
        for extra, code in (({"input": {"path": path, "base64": encoded}}, "invalid_request"),
                            ({"input": {"path": path}, "modelDir": "/x"}, "invalid_request"),
                            ({"input": {"path": path}, "options": {"nope": 1}}, "invalid_options"),
                            ({"input": {"path": path + ".missing"}}, "io_failed"),
                            ({"input": {"base64": "AAAA"}}, "decode_failed")):
            failures.append((json.dumps({"protocol": 1, "id": 9, "method": "ocr", **extra}).encode(), 9, code))
        for frame, identifier, code in failures:
            with self.subTest(frame=frame[:80]):
                server.write(frame + b"\n")
                reply = server.read()
                self.assertEqual((reply["id"], reply["ok"], reply["error"]["code"]), (identifier, False, code))
        # A per-request option must not leak into the next request.
        self.assertEqual(server.ask(method="ocr", input={"path": path}, options={"recScoreThresh": 1})["value"]["lines"], [])
        self.assertEqual(server.ask(method="ocr", input={"path": path})["value"]["text"], first["text"])
        # Arbitrary chunk boundaries, including inside a multibyte character.
        unicode_path = scratch / "請求書.png"
        shutil.copy(path, unicode_path)
        frame = json.dumps({"protocol": 1, "id": "日本", "method": "recognize", "input": {"path": str(unicode_path)}},
                           ensure_ascii=False).encode() + b"\n"
        for index in range(len(frame)):
            server.write(frame[index:index + 1])
        reply = server.read()
        self.assertEqual((reply["id"], reply["value"]["text"]), ("日本", first["text"]))
        unicode_path.unlink()
        self.assertEqual(server.ask(method="shutdown")["value"], {"status": "shutting_down"})
        self.assertEqual(server.close(), (0, b""))

    def test_eof_finishes_the_request(self):
        server = Server()
        server.send({"protocol": 1, "id": 5, "method": "ocr", "input": {"path": str(CORPUS / "single-line.png")}})
        code, rest = server.close()
        self.assertEqual((code, json.loads(rest)["id"]), (0, 5))

    def test_oversized_frame_is_fatal(self):
        server = Server()
        try:
            server.write(b" " * (64 * 1024 * 1024 + 65537))
        except BrokenPipeError:
            pass
        reply = server.read()
        self.assertEqual((reply["id"], reply["error"]["code"]), (None, "invalid_request"))
        try:
            code, rest = server.close()
        except BrokenPipeError:
            code, rest = server.process.wait(60), b""
        self.assertEqual((code, rest), (1, b""))

    @unittest.skipUnless(os.name == "posix", "uses ps")
    def test_memory_and_descriptors_stay_bounded(self):
        server = Server()
        path = str(CORPUS / "single-line.png")

        def usage():
            pid = str(server.process.pid)
            memory = int(subprocess.run(["ps", "-o", "rss=", "-p", pid], capture_output=True).stdout)
            files = len(subprocess.run(["lsof", "-p", pid], capture_output=True).stdout.splitlines())
            return memory, files
        for _ in range(40):
            self.assertTrue(server.ask(method="ocr", input={"path": path})["ok"])
        memory, files = usage()
        for _ in range(160):
            self.assertTrue(server.ask(method="ocr", input={"path": path})["ok"])
        later_memory, later_files = usage()
        self.assertEqual(files, later_files)
        self.assertLess(later_memory - memory, 40 * 1024, "KiB growth over 160 requests")
        self.assertEqual(server.close()[0], 0)


if __name__ == "__main__":
    unittest.main()
