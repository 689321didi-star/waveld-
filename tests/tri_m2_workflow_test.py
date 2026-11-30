"""Run the small external-model, replay and batch TRI-M2 workflow."""

import csv
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def call(*args, error=None):
    run = subprocess.run([str(arg) for arg in args], capture_output=True, text=True,
                         encoding="utf-8", errors="replace", timeout=140)
    if error is None:
        assert run.returncode == 0, (args, run.stdout, run.stderr)
    else:
        assert run.returncode != 0 and error in run.stderr, (args, run.stdout, run.stderr)
    return run


def read_json(path):
    return json.loads(path.read_text(encoding="utf-8"))


def rows(path):
    with path.open(newline="", encoding="utf-8") as handle:
        return list(csv.DictReader(handle))


def main(executable, fixture_program):
    with tempfile.TemporaryDirectory(prefix="wave3d-tri-m2-workflow-") as temporary:
        root = Path(temporary) / "inputs"
        call(fixture_program, "--fixtures", root)
        preflight = call(executable, "preflight", root / "two_layer.tri")
        assert read_json_text(preflight.stdout)["receivers"] == 121
        first = root / "two-layer-result"
        second = root / "perturbed-result"
        replay = root / "replay-result"
        call(executable, "run", root / "two_layer.tri")
        call(executable, "run", root / "perturbed.tri")
        call(executable, "run", root / "replay.tri")
        assert read_json(first / "evaluation/truth.json")["local_material"]["vp_m_s"] == 3500
        assert len(list((first / "wavefield").glob("*.vti"))) == 3
        assert all(row["horizontal_error_m"] for row in rows(first / "evaluation/localization.csv")
                   if row["status"] == "ok")
        w3dr = first / "forward/receivers.w3dr"
        assert digest(w3dr) == digest(second / "forward/receivers.w3dr"), "forward record changed"
        af = read_json(first / "config/manifest.json")
        bf = read_json(second / "config/manifest.json")
        rf = read_json(replay / "config/manifest.json")
        assert af["forward_model"]["sha256"] == digest(root / "two_layer.s3dm")
        assert af["record"]["sha256"] == digest(w3dr)
        assert af["forward_model"] == bf["forward_model"] == rf["forward_model"]
        assert af["reverse_model"] != bf["reverse_model"] == rf["reverse_model"]
        assert bf["model_mode"] == "perturbed" and rf["record_model_provenance"] == "w3dr_source_sidecar"
        assert not (replay / "evaluation/truth.json").exists()
        for image in (first / "imaging").glob("I*.vti"):
            assert digest(image) != digest(second / "imaging" / image.name)
            assert digest(second / "imaging" / image.name) == digest(replay / "imaging" / image.name)
            peaks = Path("imaging/peak_time_indices") / image.name
            assert digest(second / peaks) == digest(replay / peaks)
        print("PASS V4/V5 layered model, locally resolved tensor, all five images, unchanged forward records and exact perturbed W3DR replay")

        tri = root / "bad.tri"
        original = (root / "two_layer.tri").read_text()
        tri.write_text(original + "forward_model bad.s3dm\n", encoding="utf-8")
        (root / "bad.s3dm").write_bytes(b"unexpected format")
        call(executable, "preflight", tri, error="Invalid S3DM")
        tri.write_text(original + "reverse_model uniform.s3dm\n", encoding="utf-8")
        call(executable, "preflight", tri, error="grid/order/CPML differ")
        tri.write_text((root / "replay.tri").read_text() + "dt_s 0.0004\n", encoding="utf-8")
        call(executable, "preflight", tri, error="must both equal")
        tri.write_text("Wave3DTri 1\nrecord unknown.w3dr\nreverse_model two_layer.s3dm\n"
                       "cpml_frequency_hz 35\n", encoding="utf-8")
        shutil.copyfile(w3dr, root / "unknown.w3dr")
        report = call(executable, "preflight", tri)
        assert read_json_text(report.stdout)["mode"] == "unknown" and "band unknown" in report.stderr
        artifact = root / "unknown.w3dr"
        with artifact.open("r+b") as stream:
            stream.seek(-30, 2)
            byte = stream.read(1)
            stream.seek(-1, 1)
            stream.write(bytes([byte[0] ^ 0x80]))
        call(executable, "preflight", tri, error="CRC")
        call(executable, "run", root / "two_layer.tri", error="new output directory")
        assert af["record"]["sha256"] == digest(w3dr)
        batch = root / "batch"
        call(executable, "batch", batch, root / "oblique_line.tri", tri,
             root / "oblique_line.tri", error="CRC")
        summary = read_json(batch / "summary.json")["runs"]
        assert [row["completed"] for row in summary] == [True, False, True]
        for index in (0, 2):
            run = Path(summary[index]["output"])
            layout = read_json(run / "imaging/layout.json")
            assert layout["last_frame"] == 839 and layout["tail_imaged"]
            assert layout["search_box_end_m"] == [30, 200, 30, 200, 40, 165]
            assert not layout["image_volumes_written"]
            frame = rows(run / "wavefield/timeline.csv")[0]
            assert frame["frame"] == "839" and float(frame["mapped_record_time_s"]) < 0
        assert (Path(summary[1]["output"]) / "failure.log").is_file()
        print("PASS V6 bad S3DM, incompatible geometry/clock, bad W3DR CRC, missing provenance, no overwrite and batch recovery")


def read_json_text(text):
    return json.loads(text)


if __name__ == "__main__":
    main(Path(sys.argv[1]), Path(sys.argv[2]))
