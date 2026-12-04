#!/usr/bin/env python3
"""Ask the local model for one source file; build and test it in Podman.

Compiler errors and test failures go back to the model, for at most --rounds
rounds. The file is written into the repository only if everything passes.
Tests must exist first; the model never edits them.

Example:
  scripts/llm-task.py --task softphone/tasks/control-protocol.md \\
      --context modules/sip/control/inc/control_protocol.h \\
      --context modules/sip/control/test/control_test.cpp \\
      --out modules/sip/control/src/control_protocol.cpp \\
      --target control-test --target control-test-signed-char \\
      --tests control-protocol
"""
import argparse
import json
import os
import pathlib
import shutil
import subprocess
import sys
import tempfile
import time
import urllib.request

ROOT = pathlib.Path(__file__).resolve().parent.parent
MODEL = os.environ.get("LLM_MODEL", str(pathlib.Path.home() / "models/Qwen3-Coder-30B-A3B-Instruct-UD-Q3_K_XL.gguf"))
SERVER = os.environ.get("LLAMA_SERVER", str(pathlib.Path.home() / "repo/llama.cpp/build/bin/llama-server"))
PORT = os.environ.get("LLM_PORT", "8091")  # not codellm's 8080
URL = f"http://127.0.0.1:{PORT}"
ENGINE = os.environ.get("ENGINE", "podman")
IMAGE = os.environ.get("IMAGE", "sofia:latest")
FLAGS = "-Wall -Wextra -Werror -g -fsanitize=address,undefined"
FEEDBACK_LIMIT = 6000  # characters; the first errors matter most


def healthy():
    try:
        with urllib.request.urlopen(URL + "/health", timeout=2):
            return True
    except OSError:
        return False


def start_server(log):
    """Return the process we started, or None if a server was already up."""
    if healthy():
        return None
    proc = subprocess.Popen(
        [SERVER, "-m", MODEL, "--host", "127.0.0.1", "--port", PORT, "-c", "16384",
         "-ngl", "99", "-fa", "on", "--parallel", "1", "--jinja"],
        stdout=log.open("w"), stderr=subprocess.STDOUT)
    for _ in range(300):
        if healthy():
            return proc
        if proc.poll() is not None:
            break
        time.sleep(1)
    proc.kill()
    sys.exit(f"model server did not start, see {log}")


def ask(messages):
    body = json.dumps({"messages": messages, "temperature": 0.2, "max_tokens": 6000}).encode()
    request = urllib.request.Request(URL + "/v1/chat/completions", body, {"Content-Type": "application/json"})
    with urllib.request.urlopen(request, timeout=900) as response:
        choice = json.load(response)["choices"][0]
    answer = choice["message"]["content"]
    messages.append({"role": "assistant", "content": answer})
    if choice["finish_reason"] != "stop":
        return None
    if "```" not in answer:
        return answer
    block = answer.split("```", 1)[1].rsplit("```", 1)[0]
    return block.split("\n", 1)[1]  # drop the language tag


def snapshot(dest):
    """Copy the repository without ignored files (logs, captures, env files)."""
    names = subprocess.run(["git", "ls-files", "-coz", "--exclude-standard"], cwd=ROOT,
                           check=True, capture_output=True).stdout.decode().split("\0")
    for name in filter(None, names):
        source = ROOT / name
        if source.is_file() and not source.is_symlink():
            (dest / name).parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(source, dest / name)


def check(tree, targets, tests, command=None, image=IMAGE):
    """Build and test the generated code in a container with no network."""
    if command:
        run = [ENGINE, "run", "--rm", "--network", "none", "-v", f"{tree}:/src:ro", "-w", "/src",
               image, "sh", "-c", command]
        result = subprocess.run(run, capture_output=True, text=True, errors="replace", timeout=600)
        return result.returncode, result.stdout + result.stderr
    script = ('cmake -S /src -B /tmp/b -DCMAKE_CXX_FLAGS="$1" >/dev/null && shift && '
              'tests=$1 && shift && cmake --build /tmp/b -j --target "$@" 2>&1 && '
              'cd /tmp/b && timeout 300 ctest --no-tests=error --timeout 60 --output-on-failure -R "$tests" 2>&1')
    command = [ENGINE, "run", "--rm", "--network", "none", "-v", f"{tree}:/src:ro", IMAGE,
               "sh", "-c", script, "sh", FLAGS, tests, *targets]
    result = subprocess.run(command, capture_output=True, text=True, errors="replace", timeout=600)
    return result.returncode, result.stdout + result.stderr


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--task", required=True, help="task description")
    parser.add_argument("--context", action="append", default=[], help="file to show the model; repeat for the header and the tests")
    parser.add_argument("--out", required=True, help="source file the model writes, relative to the repository")
    parser.add_argument("--target", action="append", help="CMake target to build")
    parser.add_argument("--tests", help="ctest -R pattern")
    parser.add_argument("--check", help="instead of CMake: shell command run in the repository copy")
    parser.add_argument("--image", default=IMAGE, help="container image to check in")
    parser.add_argument("--lessons", default="softphone/llm-lessons.md", help="rules sent with every task")
    parser.add_argument("--rounds", type=int, default=3)
    parser.add_argument("--no-apply", action="store_true", help="never write into the repository")
    args = parser.parse_args()

    if not args.check and not (args.target and args.tests):
        parser.error("give --check, or both --target and --tests")
    out = (ROOT / args.out).resolve()
    if not out.is_relative_to(ROOT) or "test" in out.relative_to(ROOT).parts:
        sys.exit("--out must be inside the repository and not a test")

    work = pathlib.Path(tempfile.mkdtemp(prefix="llm-task-"))
    tree = work / "src"
    tree.mkdir()
    snapshot(tree)
    candidate = tree / out.relative_to(ROOT)
    candidate.parent.mkdir(parents=True, exist_ok=True)

    prompt = (ROOT / args.task).read_text()
    for name in args.context:
        prompt += f"\n--- {name} ---\n{(ROOT / name).read_text()}"
    messages = [
        {"role": "system", "content": "You are a careful developer. Reply with exactly one code block "
                                      "holding the complete file, nothing else.\n\n" + (ROOT / args.lessons).read_text()},
        {"role": "user", "content": prompt},
    ]

    print(f"attempts and logs: {work}")
    server = start_server(work / "server.log")
    try:
        for number in range(1, args.rounds + 1):
            started = time.monotonic()
            code = ask(messages)
            if code is None:
                print(f"round {number}: reply cut off")
                break
            candidate.write_text(code)
            (work / f"round{number}{out.suffix}").write_text(code)
            status, output = check(tree, args.target, args.tests, args.check, args.image)
            (work / f"round{number}.log").write_text(output)
            verdict = "passed" if status == 0 else "failed"
            print(f"round {number}: {verdict} ({time.monotonic() - started:.0f} s)", flush=True)
            if status == 0:
                if not args.no_apply:
                    out.parent.mkdir(parents=True, exist_ok=True)
                    out.write_text(code)
                    print(f"written to {args.out}; review it before committing")
                return 0
            messages.append({"role": "user", "content": "The build or tests failed. Fix the code and return "
                                                        "the complete file.\n" + output[:FEEDBACK_LIMIT]})
        print("not passed: take over by hand")
        return 1
    finally:
        if server:
            server.terminate()
            server.wait(timeout=60)
            print("model server stopped")


if __name__ == "__main__":
    sys.exit(main())
