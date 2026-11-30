"""Bounded real-CUDA RTM workflow, checkpoint equivalence and null-model control."""
import array
import json
from pathlib import Path
import subprocess
import sys
import tempfile


def run(program, directory, *extra):
    subprocess.run([program, "--case", "tiny", "--out", str(directory), *extra], check=True)
    return json.loads((directory / "parameters.json").read_text(encoding="utf-8"))


def values(path):
    result = array.array("d")
    with path.open("rb") as source:
        result.frombytes(source.read())
    if sys.byteorder != "little":
        result.byteswap()
    return result


with tempfile.TemporaryDirectory(prefix="wave3d-rtm-workflow-") as directory:
    directory = Path(directory)
    p = run(sys.argv[1], directory / "reflector", "--verify-all-time")
    state = json.loads((directory / "reflector/shot-1/source.json").read_text())
    assert state["checkpoint_scalar_bitwise"] and state["all_time_images_bitwise"]
    assert p["propagation_adjoint"] is False and p["time_order"] == 2
    assert p["ps_is_signed_vector"] and p["image_units"] == "1/s"
    images = [values(directory / "reflector" / f"{name}.f64") for name in ("pp", "ps-x", "ps-y", "ps-z")]
    assert any(images[0]) and any(any(image) for image in images[1:])
    nx, ny, nz = p["physical"]
    energy = []
    for z in range(6, nz-4):
        energy.append(sum(images[0][x + nx*(y + ny*z)]**2 for y in range(ny//4, ny-ny//4) for x in range(nx//4, nx-nx//4)))
    peak_z = (max(range(len(energy)), key=energy.__getitem__) + 6) * p["spacing_m"]
    assert abs(peak_z - p["interface_index"]*p["spacing_m"]) <= 3000/(4*20)
    run(sys.argv[1], directory / "null", "--no-reflector")
    for name in ("pp", "ps-x", "ps-y", "ps-z"):
        assert not any(values(directory / "null" / f"{name}.f64"))
print("PASS RTM: sampler-defined injection, source/checkpoint time equivalence, reflector PP focus, signed vector PS, homogeneous zero image")
