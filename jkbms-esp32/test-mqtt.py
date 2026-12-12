#!/usr/bin/env python3
"""Exercise real MQTT queue methods without an ESP32 or broker."""
import argparse
import json
import os
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent
sys.path.insert(0, str(ROOT / "scripts"))
from mqtt_compat import patch_source, patch_tcp_source


def method(source, signature):
    start = source.index(signature)
    body = source.index("{", start)
    depth = 1
    end = body + 1
    while depth:
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return source[start:end]


def run(source, tcp_source):
    signatures = [
        "void AsyncMqttClient::_addBack(",
        "void AsyncMqttClient::_handleQueue(",
        "void AsyncMqttClient::_onPoll(",
        "void AsyncMqttClient::_onPubAck(",
        "uint16_t AsyncMqttClient::publish(",
    ]
    with tempfile.TemporaryDirectory(prefix="jkbms-mqtt-") as directory:
        path = Path(directory)
        (path / "mqtt-under-test.inc").write_text(
            "\n".join(method(source, s) for s in signatures)
            + "\n" + method(tcp_source, "void AsyncClient::close(")
        )
        subprocess.run([
            "c++", "-std=c++11", "-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter",
            "-fsanitize=address,undefined", "-fno-omit-frame-pointer", "-g",
            "-I", directory, str(ROOT / "test/mqtt-transport.cpp"), "-o", str(path / "test"),
        ], check=True)
        # LeakSanitizer cannot run under the workspace's ptrace sandbox. Keep
        # address/undefined-behavior checks, including the QoS 0 lifetime check.
        environment = {**os.environ, "ASAN_OPTIONS": "detect_leaks=0"}
        subprocess.run([str(path / "test")], check=True, env=environment, cwd=directory)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--source", type=Path, default=ROOT / ".pio/libdeps/magicbit/AsyncMqttClient/src/AsyncMqttClient.cpp")
    parser.add_argument("--tcp-source", type=Path)
    args = parser.parse_args()
    source = args.source.read_text()
    patched = patch_source(source)
    assert patch_source(patched) == patched
    tcp_path = args.tcp_source
    if tcp_path is None:
        for candidate in args.source.parents[2].iterdir():
            manifest = candidate / "library.json"
            if not manifest.exists():
                continue
            metadata = json.loads(manifest.read_text())
            if metadata.get("name") == "AsyncTCP" and metadata.get("version") == "1.1.1":
                tcp_path = candidate / "src/AsyncTCP.cpp"
                break
    if tcp_path is None:
        parser.error("Build the firmware first to install AsyncTCP 1.1.1")
    patched_tcp = patch_tcp_source(tcp_path.read_text())
    assert patch_tcp_source(patched_tcp) == patched_tcp
    run(patched, patched_tcp)
