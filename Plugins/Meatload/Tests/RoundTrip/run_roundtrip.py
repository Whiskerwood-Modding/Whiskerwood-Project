#!/usr/bin/env python3
"""Cross-platform round-trip test runner for Meatload blueprint reconstruction.

Runs against two copies of a game project:
  - SourceProject authors and snapshots the test blueprints (Specs, Golden).
  - VerifyProject mounts the cooked mod chunk and rebuilds the cooked blueprints
    to compare them against the golden snapshots (Reports).
"""

from __future__ import annotations

import argparse
import json
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

LOG_PATTERN = re.compile(
    r"LogMeatloadRoundTrip"
    r"|LogBPRoundTripAuthor: (Error|Display: Built)"
    r"|Error:|error:|error |Result:"
    r"|BUILD (SUCCESSFUL|FAILED)"
    r"|LogCook: Display: Cook"
)


def host_paths(engine: Path) -> dict[str, Path | str]:
    if sys.platform == "win32":
        return {
            "platform": "Win64",
            "bin_subdir": "Win64",
            "build": engine / "Engine" / "Build" / "BatchFiles" / "Build.bat",
            "run_uat": engine / "Engine" / "Build" / "BatchFiles" / "RunUAT.bat",
            "editor": engine / "Engine" / "Binaries" / "Win64" / "UnrealEditor-Cmd.exe",
            "unreal_pak": engine / "Engine" / "Binaries" / "Win64" / "UnrealPak.exe",
        }
    return {
        "platform": "Linux",
        "bin_subdir": "Linux",
        "build": engine / "Engine" / "Build" / "BatchFiles" / "Linux" / "Build.sh",
        "run_uat": engine / "Engine" / "Build" / "BatchFiles" / "RunUAT.sh",
        "editor": engine / "Engine" / "Binaries" / "Linux" / "UnrealEditor-Cmd",
        "unreal_pak": engine / "Engine" / "Binaries" / "Linux" / "UnrealPak",
    }


def cooked_dir_name(cook_platform: str) -> str:
    return "Windows" if cook_platform == "Win64" else cook_platform


def invoke_step(name: str, cmd: list[str], *, allow_failure: bool = False) -> int:
    print(f"=== {name}", flush=True)
    proc = subprocess.Popen(
        cmd,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        encoding="utf-8",
        errors="replace",
    )
    assert proc.stdout is not None
    for line in proc.stdout:
        line = line.rstrip("\r\n")
        if LOG_PATTERN.search(line):
            print(line, flush=True)
    rc = proc.wait()
    if rc != 0:
        if not allow_failure:
            raise SystemExit(f"{name} failed with exit code {rc}")
        print(f"{name} reported failures (exit code {rc})", flush=True)
    return rc


def sync_build_ids(
    engine: Path,
    bin_subdir: str,
    build_script: Path,
    editor_target: str,
    host_platform: str,
    projects: list[Path],
) -> None:
    version_file = engine / "Engine" / "Binaries" / bin_subdir / "UnrealEditor.version"
    if not version_file.is_file():
        return
    want_id = json.loads(version_file.read_text(encoding="utf-8")).get("BuildId")
    if not want_id:
        return

    for project in projects:
        proj_dir = project.parent
        stale: list[Path] = []
        for mod_file in proj_dir.rglob("UnrealEditor.modules"):
            if mod_file.parent.name != bin_subdir:
                continue
            try:
                data = json.loads(mod_file.read_text(encoding="utf-8"))
            except (OSError, json.JSONDecodeError):
                continue
            if data.get("BuildId") != want_id:
                stale.append(mod_file)
        if stale:
            for mod_file in stale:
                mod_file.unlink()
            invoke_step(
                f"Sync BuildId for {project}",
                [
                    str(build_script),
                    editor_target,
                    host_platform,
                    "Development",
                    f"-Project={project}",
                    "-WaitMutex",
                ],
            )


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Run Meatload blueprint round-trip tests.")
    parser.add_argument("--source-project", required=True, help="Path to source .uproject")
    parser.add_argument("--verify-project", required=True, help="Path to verify .uproject")
    parser.add_argument("--engine", required=True, help="Path to Unreal Engine root")
    parser.add_argument("--mod", default="BPRoundTrip", help="Mod folder name under Content/Mods")
    parser.add_argument("--chunk-id", type=int, default=1, help="Pak chunk ID for the test mod")
    parser.add_argument("--cook-platform", default="Win64", help="Target cook platform (default: Win64)")
    parser.add_argument("--iostore", action="store_true", help="Cook and stage IoStore containers instead of legacy .pak")
    parser.add_argument("--skip-build", action="store_true")
    parser.add_argument("--skip-author", action="store_true")
    parser.add_argument("--skip-snapshot", action="store_true")
    parser.add_argument("--skip-cook", action="store_true")
    parser.add_argument("--skip-verify", action="store_true")
    args = parser.parse_args(argv)

    source_project = Path(args.source_project).resolve()
    verify_project = Path(args.verify_project).resolve()
    engine = Path(args.engine).resolve()
    source_dir = source_project.parent
    verify_dir = verify_project.parent
    project_name = source_project.stem
    editor_target = f"{project_name}Editor"
    script_dir = Path(__file__).resolve().parent

    paths = host_paths(engine)
    host_platform = str(paths["platform"])
    bin_subdir = str(paths["bin_subdir"])
    build_script = Path(paths["build"])
    run_uat = Path(paths["run_uat"])
    editor = Path(paths["editor"])
    unreal_pak = Path(paths["unreal_pak"])

    cook_dir_name = cooked_dir_name(args.cook_platform)
    golden_dir = source_dir / "RoundTrip" / "Golden"
    specs_dir = source_dir / "RoundTrip" / "Specs"
    report_dir = verify_dir / "RoundTrip" / "Reports"
    container_dir = verify_dir / "RoundTripContainers"
    paks_dir = source_dir / cook_dir_name / project_name / "Content" / "Paks"

    if not args.skip_build:
        for project in (source_project, verify_project):
            invoke_step(
                f"Build {project}",
                [
                    str(build_script),
                    editor_target,
                    host_platform,
                    "Development",
                    f"-Project={project}",
                    "-WaitMutex",
                ],
            )
        sync_build_ids(
            engine,
            bin_subdir,
            build_script,
            editor_target,
            host_platform,
            [source_project, verify_project],
        )

    if not args.skip_author:
        print("=== Generate specs", flush=True)
        suite_py = script_dir / "Authoring" / "suite.py"
        rc = subprocess.call([sys.executable, str(suite_py), str(specs_dir)])
        if rc != 0:
            raise SystemExit(f"suite.py failed with exit code {rc}")
        invoke_step(
            "Author test blueprints",
            [
                str(editor),
                str(source_project),
                "-run=BPRoundTripAuthor",
                f"-Specs={specs_dir}",
                "-unattended",
                "-nop4",
                "-nosplash",
                "-notraceserver",
                "-stdout",
                "-FullStdOutLogOutput",
            ],
        )

    if not args.skip_snapshot:
        invoke_step(
            "Snapshot source blueprints",
            [
                str(editor),
                str(source_project),
                "-run=MeatloadRoundTrip",
                "-Snapshot",
                f"-Path=/Game/Mods/{args.mod}",
                f"-Out={golden_dir}",
                "-unattended",
                "-nop4",
                "-nosplash",
                "-notraceserver",
                "-stdout",
                "-FullStdOutLogOutput",
            ],
        )

    if not args.skip_cook:
        cook_args = [
            str(run_uat),
            "BuildCookRun",
            f"-project={source_project}",
            f"-platform={args.cook_platform}",
            "-clientconfig=Shipping",
            "-cook",
            "-SkipStagingTargets",
            "-AdditionalCookerOptions=-notraceserver",
            "-nocompileeditor",
            "-nop4",
            "-utf8output",
            "-unattended",
        ]
        if args.iostore:
            cook_args.extend(
                [
                    "-stage",
                    "-pak",
                    "-iostore",
                    f"-ChunksToPak=pakchunk{args.chunk_id}",
                    "-archive",
                    f"-archivedirectory={source_dir}",
                ]
            )
        invoke_step("Cook source project", cook_args)

        if container_dir.exists():
            for item in container_dir.iterdir():
                if item.is_file():
                    item.unlink()
        container_dir.mkdir(parents=True, exist_ok=True)

        if args.iostore:
            chunk_files = sorted(paks_dir.glob(f"pakchunk{args.chunk_id}-*"))
            if not chunk_files:
                raise SystemExit(
                    f"No pakchunk{args.chunk_id} files in {paks_dir}. Is the mod's PAL ChunkId {args.chunk_id}?"
                )
            for chunk_file in chunk_files:
                shutil.copy2(chunk_file, container_dir / chunk_file.name)
            print(f"Copied {len(chunk_files)} chunk file(s) to {container_dir}", flush=True)
        else:
            cooked_mod_dir = (
                source_dir / "Saved" / "Cooked" / cook_dir_name / project_name / "Content" / "Mods" / args.mod
            )
            if not cooked_mod_dir.is_dir():
                raise SystemExit(f"Cooked mod directory not found: {cooked_mod_dir}")
            build_version = engine / "Engine" / "Build" / "Build.version"
            pak_list = container_dir / "paklist.txt"
            out_pak = container_dir / f"pakchunk{args.chunk_id}-{cook_dir_name}.pak"

            # Include Engine/Build/Build.version and <Project>/<Project>.uproject so the pak's mount point stays
            # at ../../../ and ModkitConfigureAsGameContent remaps /Game/... into VerifyProject.
            lines = [
                f'"{build_version}" "../../../Engine/Build/Build.version"',
                f'"{source_project}" "../../../{project_name}/{project_name}.uproject"',
            ]
            for file_path in sorted(p for p in cooked_mod_dir.rglob("*") if p.is_file()):
                rel = file_path.relative_to(cooked_mod_dir).as_posix()
                lines.append(f'"{file_path}" "../../../{project_name}/Content/Mods/{args.mod}/{rel}"')
            pak_list.write_text("\n".join(lines) + "\n", encoding="utf-8")
            invoke_step("Pack cooked mod", [str(unreal_pak), str(out_pak), f"-create={pak_list}"])
            pak_list.unlink()

        game_install_file = verify_dir / "GameInstallDirectory.txt"
        if not game_install_file.exists():
            game_install_file.write_text(str(container_dir) + os.linesep, encoding="utf-8")
            print(f"Wrote {container_dir} to {game_install_file}", flush=True)

    verify_rc = 0
    if not args.skip_verify:
        verify_rc = invoke_step(
            "Rebuild and compare",
            [
                str(editor),
                str(verify_project),
                "-run=MeatloadRoundTrip",
                "-Verify",
                f"-Golden={golden_dir}",
                "-OutPath=/Game/RoundTripOut",
                f"-Report={report_dir}",
                "-unattended",
                "-nop4",
                "-nosplash",
                "-notraceserver",
                "-stdout",
                "-FullStdOutLogOutput",
            ],
            allow_failure=True,
        )
        summary = report_dir / "summary.md"
        if not summary.is_file():
            raise SystemExit(f"Expected summary report not found: {summary}")
        print(summary.read_text(encoding="utf-8"), end="", flush=True)

    return verify_rc


if __name__ == "__main__":
    raise SystemExit(main())
