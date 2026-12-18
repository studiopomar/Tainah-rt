#!/usr/bin/env python3
"""Compila o Tainah, executa os testes e monta o pacote de distribuição."""
import argparse
import math
import os
import pathlib
import shutil
import struct
import subprocess
import sys
import wave


ROOT = pathlib.Path(__file__).resolve().parent
LIBRARY_NAMES = ("tainah_motor.dll", "libtainah_motor.dylib", "libtainah_motor.so.1")


def run(command, **kwargs):
    subprocess.run(command, check=True, **kwargs)


def configure_and_build(build):
    configure = ["cmake", "-S", str(ROOT), "-B", str(build), "-DBUILD_TESTING=ON"]
    if sys.platform == "win32":
        configure += ["-A", os.environ.get("TAINAH_WINDOWS_ARCH", "x64")]
    run(configure)
    run(["cmake", "--build", str(build), "--config", "Release", "--parallel", "4"])
    run(["ctest", "--test-dir", str(build), "-C", "Release",
         "-R", "tainah_(abi|timing)", "--no-tests=error", "--output-on-failure"])


def find_one(build, names, what):
    found = [path for name in names for path in build.rglob(name)
             if path.is_file() and "CMakeFiles" not in path.parts]
    if len(found) != 1:
        raise SystemExit(f"era esperado um(a) {what}; encontrados: {found}")
    return found[0]


def package_artifacts(build, package):
    library = find_one(build, LIBRARY_NAMES, "biblioteca")
    executable = find_one(build, ("Tainah.exe",) if sys.platform == "win32" else ("Tainah",), "executável Tainah")
    package.mkdir(parents=True, exist_ok=True)
    shutil.copy2(library, package / library.name)
    if sys.platform == "darwin":
        shutil.copy2(library, package / "libtainah_motor.1.dylib")
    shutil.copy2(executable, package / executable.name)
    shutil.copy2(ROOT / "LICENSE", package / "LICENSE")
    shutil.copy2(ROOT / "NOTICE.md", package / "NOTICE.md")
    shutil.copy2(ROOT / "third_party" / "world" / "LICENSE.txt", package / "licenca-WORLD.txt")
    shutil.copy2(ROOT / "resources" / "Tainah.yaml", package / "Tainah.yaml")
    return package / executable.name, package / library.name


def smoke_test(work, executable):
    """Renderiza uma nota curta pela CLI e confere taxa, duração e presença de áudio."""
    test_dir = work / "cli-smoke-test"
    test_dir.mkdir(parents=True, exist_ok=True)
    input_wav = test_dir / "entrada.wav"
    output_wav = test_dir / "saida.wav"
    rate = 44100
    with wave.open(str(input_wav), "wb") as wav:
        wav.setnchannels(1)
        wav.setsampwidth(2)
        wav.setframerate(rate)
        samples = (int(10000 * (math.sin(2 * math.pi * 220 * i / rate) + 0.2 * math.sin(2 * math.pi * 440 * i / rate)))
                   for i in range(rate))
        wav.writeframes(b"".join(struct.pack("<h", sample) for sample in samples))
    run([str(executable), str(input_wav), str(output_wav), "A3", "100", "g0B0H0",
         "0", "250", "50", "0", "100", "0", "!120", "AABk#48#"])
    with wave.open(str(output_wav), "rb") as wav:
        samples = wav.readframes(wav.getnframes())
        if wav.getnchannels() != 1 or wav.getframerate() != rate or wav.getnframes() != 11025:
            raise SystemExit("o teste do executável produziu taxa ou duração inesperada")
        if not samples or max(abs(value[0]) for value in struct.iter_unpack("<h", samples)) < 1:
            raise SystemExit("o teste do executável produziu áudio silencioso")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=pathlib.Path, help="diretório para os artefatos finais")
    args = parser.parse_args()

    work = ROOT / "build"
    build = work / "cmake"
    package = args.output.resolve() if args.output else work / "package"

    configure_and_build(build)
    executable, library = package_artifacts(build, package)
    smoke_test(work, executable)
    run([sys.executable, str(ROOT / "tests" / "cli_test.py"), str(executable), str(library)])
    print("Executável testado: WAV mono, 44,1 kHz, 250 ms e áudio presente.")
    print(package)


if __name__ == "__main__":
    main()
