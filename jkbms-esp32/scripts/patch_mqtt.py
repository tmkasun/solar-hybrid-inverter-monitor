"""PlatformIO post script: applied after library dependency resolution."""
import json
import sys
from pathlib import Path

Import("env")

sys.path.insert(0, str(Path(env.subst("$PROJECT_DIR")) / "scripts"))
from mqtt_compat import patch_source, patch_tcp_source

library = Path(env.subst("$PROJECT_LIBDEPS_DIR")) / env.subst("$PIOENV") / "AsyncMqttClient"
if json.loads((library / "library.json").read_text())["version"] != "0.9.0":
    raise RuntimeError("Review MQTT compatibility fixes before changing AsyncMqttClient")
path = library / "src" / "AsyncMqttClient.cpp"
original = path.read_text()
patched = patch_source(original)
if patched != original:
    path.write_text(patched)
    print("Applied AsyncMqttClient TCP backpressure, packet lifetime, and PUBACK fixes")

# A transitive modern AsyncTCP can also exist in libdeps; patch the exact pinned
# version selected by lib_deps, not whichever directory happens to be named first.
libraries = library.parent
tcp_libraries = [
    candidate for candidate in libraries.iterdir()
    if (candidate / "library.json").exists()
    and json.loads((candidate / "library.json").read_text()).get("name") == "AsyncTCP"
    and json.loads((candidate / "library.json").read_text()).get("version") == "1.1.1"
]
if len(tcp_libraries) != 1:
    raise RuntimeError("Expected the pinned AsyncTCP 1.1.1; review TCP close fix")
tcp_path = tcp_libraries[0] / "src" / "AsyncTCP.cpp"
original = tcp_path.read_text()
patched = patch_tcp_source(original)
if patched != original:
    tcp_path.write_text(patched)
    print("Applied AsyncTCP forced-close fix")
