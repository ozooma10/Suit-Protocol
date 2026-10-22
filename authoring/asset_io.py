"""Small filesystem helpers shared by offline authoring tools."""
import hashlib
import importlib.util
from pathlib import Path


def digest(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def normalize(path):
    path = str(path).strip().replace("\\", "/").lower()
    for prefix in ("./", "data/"):
        if path.startswith(prefix):
            path = path[len(prefix):]
    return path


def model_path(path):
    return normalize(path).removeprefix("meshes/")


def load_converter(path):
    path = Path(path).resolve()
    spec = importlib.util.spec_from_file_location("MeshConverter", path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module
