# Round-trip test for blueprint reconstruction, run against two copies of a game project:
#  SourceProject authors and snapshots the test blueprints, VerifyProject rebuilds their cooked versions.
#  Generated files (Specs, Golden) go in the source project's RoundTrip folder, reports in the verify project's.
#  0. build both projects so their module build IDs match the engine
#  0b. author the generated test blueprints from Authoring/suite.py (BPRoundTripAuthoring plugin)
#  1. snapshot the uncooked test blueprints in the source project (the golden files)
#  2. cook the source project so the test mod lands in its own chunk
#  3. copy only that chunk into the verify project's container folder
#  4. rebuild the cooked blueprints in the verify project and compare them to the golden files
param(
    [Parameter(Mandatory)][string]$SourceProject,
    [Parameter(Mandatory)][string]$VerifyProject,
    [Parameter(Mandatory)][string]$Engine,
    [string]$Mod = 'BPRoundTrip',
    [int]$ChunkId = 1,
    [switch]$IoStore,
    [string]$Python = '',
    [switch]$SkipBuild,
    [switch]$SkipAuthor,
    [switch]$SkipSnapshot,
    [switch]$SkipCook,
    [switch]$SkipVerify
)
$ErrorActionPreference = 'Stop'

$SourceProject = (Resolve-Path $SourceProject).Path
$VerifyProject = (Resolve-Path $VerifyProject).Path
$Engine = (Resolve-Path $Engine).Path
$SourceDir = Split-Path -Parent $SourceProject
$VerifyDir = Split-Path -Parent $VerifyProject
$ProjectName = [System.IO.Path]::GetFileNameWithoutExtension($SourceProject)
$EditorTarget = "${ProjectName}Editor"
$Editor = Join-Path $Engine 'Engine\Binaries\Win64\UnrealEditor-Cmd.exe'
$RunUAT = Join-Path $Engine 'Engine\Build\BatchFiles\RunUAT.bat'
$GoldenDir = Join-Path $SourceDir 'RoundTrip\Golden'
$SpecsDir = Join-Path $SourceDir 'RoundTrip\Specs'
$ReportDir = Join-Path $VerifyDir 'RoundTrip\Reports'
$ContainerDir = Join-Path $VerifyDir 'RoundTripContainers'
$PaksDir = Join-Path $SourceDir "Windows\$ProjectName\Content\Paks"

if (-not $Python) {
    $bundledPython = Join-Path $Engine 'Engine\Binaries\ThirdParty\Python3\Win64\python.exe'
    $Python = if (Test-Path $bundledPython) { $bundledPython } else { 'python' }
}

function Invoke-Step([string]$Name, [string]$Exe, [string[]]$Arguments, [switch]$AllowFailure) {
    Write-Host "=== $Name" -ForegroundColor Cyan
    & $Exe @Arguments 2>&1 | ForEach-Object {
        $line = "$_"
        if ($line -match 'LogMeatloadRoundTrip|LogBPRoundTripAuthor: (Error|Display: Built)|Error:|error |Result:|BUILD (SUCCESSFUL|FAILED)|LogCook: Display: Cook') { Write-Host $line }
    }
    if ($LASTEXITCODE -ne 0) {
        if (-not $AllowFailure) { throw "$Name failed with exit code $LASTEXITCODE" }
        Write-Host "$Name reported failures (exit code $LASTEXITCODE)" -ForegroundColor Yellow
    }
}

# Engine rebuilds change the engine build ID, so both projects' module manifests have to be rebuilt to match
if (-not $SkipBuild) {
    $BuildBat = Join-Path $Engine 'Engine\Build\BatchFiles\Build.bat'
    foreach ($project in $SourceProject, $VerifyProject) {
        Invoke-Step "Build $project" $BuildBat @($EditorTarget, 'Win64', 'Development', "-Project=$project", '-WaitMutex')
    }

    # Building the second project against a source engine can mint a fresh BuildId, leaving the first project's .modules stale.
    $engineVersionFile = Join-Path $Engine 'Engine\Binaries\Win64\UnrealEditor.version'
    if (Test-Path $engineVersionFile) {
        $wantBuildId = (Get-Content $engineVersionFile -Raw | ConvertFrom-Json).BuildId
        foreach ($project in $SourceProject, $VerifyProject) {
            $projDir = Split-Path -Parent $project
            $stale = Get-ChildItem -Path $projDir -Filter 'UnrealEditor.modules' -Recurse -ErrorAction SilentlyContinue | Where-Object {
                (Get-Content $_.FullName -Raw | ConvertFrom-Json).BuildId -ne $wantBuildId
            }
            if ($stale) {
                $stale | Remove-Item -Force
                Invoke-Step "Sync BuildId for $project" $BuildBat @($EditorTarget, 'Win64', 'Development', "-Project=$project", '-WaitMutex')
            }
        }
    }
}

if (-not $SkipAuthor) {
    Write-Host "=== Generate specs" -ForegroundColor Cyan
    & $Python (Join-Path $PSScriptRoot 'Authoring\suite.py') $SpecsDir
    if ($LASTEXITCODE -ne 0) { throw "suite.py failed with exit code $LASTEXITCODE" }
    Invoke-Step 'Author test blueprints' $Editor @(
        $SourceProject, '-run=BPRoundTripAuthor', "-Specs=$SpecsDir",
        '-unattended', '-nop4', '-nosplash', '-stdout', '-FullStdOutLogOutput')
}

if (-not $SkipSnapshot) {
    Invoke-Step 'Snapshot source blueprints' $Editor @(
        $SourceProject, '-run=MeatloadRoundTrip', '-Snapshot', "-Path=/Game/Mods/$Mod", "-Out=$GoldenDir",
        '-unattended', '-nop4', '-nosplash', '-stdout', '-FullStdOutLogOutput')
}

if (-not $SkipCook) {
    $cookArgs = @(
        'BuildCookRun', "-project=$SourceProject", '-platform=Win64', '-clientconfig=Shipping',
        '-cook', '-SkipStagingTargets', '-nocompileeditor', '-nop4', '-utf8output', '-unattended'
    )
    if ($IoStore) {
        $cookArgs += @('-stage', '-pak', '-iostore', "-ChunksToPak=pakchunk$ChunkId", '-archive', "-archivedirectory=$SourceDir")
    }
    Invoke-Step 'Cook source project' $RunUAT $cookArgs

    if (Test-Path $ContainerDir) { Get-ChildItem $ContainerDir -File | Remove-Item -Force }
    New-Item -ItemType Directory -Force $ContainerDir | Out-Null

    if ($IoStore) {
        $chunkFiles = Get-ChildItem $PaksDir -Filter "pakchunk$ChunkId-*"
        if ($chunkFiles.Count -eq 0) { throw "No pakchunk$ChunkId files in $PaksDir. Is the mod's PAL ChunkId $ChunkId?" }
        $chunkFiles | Copy-Item -Destination $ContainerDir
        Write-Host "Copied $($chunkFiles.Count) chunk file(s) to $ContainerDir"
    } else {
        $cookedModDir = Join-Path $SourceDir "Saved\Cooked\Windows\$ProjectName\Content\Mods\$Mod"
        if (-not (Test-Path $cookedModDir)) { throw "Cooked mod directory not found: $cookedModDir" }
        $unrealPak = Join-Path $Engine 'Engine\Binaries\Win64\UnrealPak.exe'
        $buildVersion = Join-Path $Engine 'Engine\Build\Build.version'
        $pakList = Join-Path $ContainerDir 'paklist.txt'
        $outPak = Join-Path $ContainerDir "pakchunk$ChunkId-Windows.pak"

        # Include Engine/Build/Build.version and <Project>/<Project>.uproject so the pak's mount point stays
        # at ../../../ and ModkitConfigureAsGameContent remaps /Game/... into VerifyProject.
        $lines = [System.Collections.Generic.List[string]]::new()
        $lines.Add("`"$buildVersion`" `"../../../Engine/Build/Build.version`"")
        $lines.Add("`"$SourceProject`" `"../../../$ProjectName/$ProjectName.uproject`"")
        Get-ChildItem -Path $cookedModDir -Recurse -File | ForEach-Object {
            $rel = $_.FullName.Substring($cookedModDir.Length + 1).Replace('\', '/')
            $lines.Add("`"$($_.FullName)`" `"../../../$ProjectName/Content/Mods/$Mod/$rel`"")
        }
        Set-Content -Path $pakList -Value $lines -Encoding ASCII
        Invoke-Step 'Pack cooked mod' $unrealPak @($outPak, "-create=$pakList")
        Remove-Item -Force $pakList
    }

    $gameInstallFile = Join-Path $VerifyDir 'GameInstallDirectory.txt'
    if (-not (Test-Path $gameInstallFile)) {
        Set-Content -Path $gameInstallFile -Value $ContainerDir -Encoding ASCII
        Write-Host "Wrote $ContainerDir to $gameInstallFile"
    }
}

if (-not $SkipVerify) {
    Invoke-Step 'Rebuild and compare' $Editor @(
        $VerifyProject, '-run=MeatloadRoundTrip', '-Verify', "-Golden=$GoldenDir", '-OutPath=/Game/RoundTripOut', "-Report=$ReportDir",
        '-unattended', '-nop4', '-nosplash', '-stdout', '-FullStdOutLogOutput') -AllowFailure
    Get-Content (Join-Path $ReportDir 'summary.md')
}
