[CmdletBinding()]
param(
    [string]$BuildDirectory = "build"
)

$ErrorActionPreference = "Stop"

$repoRoot = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot "..\..")).Path
$buildDir = [System.IO.Path]::GetFullPath((Join-Path $repoRoot $BuildDirectory))
$exePath = Join-Path $buildDir "attack-shark-x11.exe"
$issPath = Join-Path $PSScriptRoot "installer.iss"
$distDir = Join-Path $repoRoot "dist\windows"
$portableDir = Join-Path $distDir "portable"

if (-not (Test-Path -LiteralPath (Join-Path $buildDir "CMakeCache.txt"))) {
    throw "No configured CMake build found at '$buildDir'. Configure the project first."
}

$cmake = Get-Command cmake.exe -ErrorAction Stop
$windeployqt = Get-Command windeployqt.exe -ErrorAction Stop
$iscc = Get-Command ISCC.exe -ErrorAction SilentlyContinue
if (-not $iscc) {
    $isccPath = Join-Path $env:LOCALAPPDATA "Programs\Inno Setup 6\ISCC.exe"
    if (Test-Path -LiteralPath $isccPath) {
        $isccExecutable = $isccPath
    } else {
        throw "Inno Setup 6 (ISCC.exe) is required to build the installer."
    }
} else {
    $isccExecutable = $iscc.Source
}

& $cmake.Source --build $buildDir --parallel
if ($LASTEXITCODE -ne 0) {
    throw "CMake build failed with exit code $LASTEXITCODE."
}
if (-not (Test-Path -LiteralPath $exePath)) {
    throw "Build did not produce '$exePath'."
}

$cmakeLists = Get-Content -LiteralPath (Join-Path $repoRoot "CMakeLists.txt") -Raw
if ($cmakeLists -notmatch 'project\(\s*attack-shark-x11-cross-platform\s+VERSION\s+([0-9.]+)') {
    throw "Could not read the project version from CMakeLists.txt."
}
$version = $Matches[1]

New-Item -ItemType Directory -Path $distDir -Force | Out-Null
if (Test-Path -LiteralPath $portableDir) {
    $resolvedPortableDir = (Resolve-Path -LiteralPath $portableDir).Path
    if (-not $resolvedPortableDir.StartsWith($distDir, [System.StringComparison]::OrdinalIgnoreCase)) {
        throw "Refusing to replace portable output outside '$distDir'."
    }
    Remove-Item -LiteralPath $resolvedPortableDir -Recurse -Force
}
New-Item -ItemType Directory -Path $portableDir | Out-Null
Copy-Item -LiteralPath $exePath -Destination $portableDir

$portableExe = Join-Path $portableDir "attack-shark-x11.exe"
& $windeployqt.Source --release --compiler-runtime --no-translations --dir $portableDir $portableExe
if ($LASTEXITCODE -ne 0) {
    throw "windeployqt failed with exit code $LASTEXITCODE."
}

$buildCache = Get-Content -LiteralPath (Join-Path $buildDir "CMakeCache.txt") -Raw
$compilerMatch = [regex]::Match($buildCache, 'CMAKE_CXX_COMPILER:FILEPATH=([^\r\n]+)')
if ($compilerMatch.Success -and $compilerMatch.Groups[1].Value -match '(?i)mingw|msys') {
    $ldd = Get-Command ldd.exe -ErrorAction Stop
    $cygpath = Get-Command cygpath.exe -ErrorAction Stop
    $qtBinDir = (Resolve-Path -LiteralPath (Split-Path $windeployqt.Source -Parent)).Path
    $runtimeSourceDirs = @($qtBinDir)
    if ($compilerMatch.Success) {
        $compilerBinDir = Split-Path $compilerMatch.Groups[1].Value -Parent
        if (Test-Path -LiteralPath $compilerBinDir) {
            $runtimeSourceDirs += (Resolve-Path -LiteralPath $compilerBinDir).Path
        }
    }
    $runtimeSourceDirsUnix = foreach ($runtimeSourceDir in $runtimeSourceDirs) {
        $unixPath = (& $cygpath.Source -u $runtimeSourceDir).Trim()
        if ($LASTEXITCODE -ne 0) {
            throw "Could not convert runtime directory '$runtimeSourceDir' to an MSYS path."
        }
        $unixPath.TrimEnd("/")
    }

    $pendingBinaries = [System.Collections.Generic.Queue[string]]::new()
    $processedBinaries = [System.Collections.Generic.HashSet[string]]::new(
        [System.StringComparer]::OrdinalIgnoreCase
    )
    $copiedRuntimeDependencies = [System.Collections.Generic.HashSet[string]]::new(
        [System.StringComparer]::OrdinalIgnoreCase
    )
    $pendingBinaries.Enqueue($portableExe)
    foreach ($dll in Get-ChildItem -LiteralPath $portableDir -Filter "*.dll" -Recurse -File) {
        $pendingBinaries.Enqueue($dll.FullName)
    }

    while ($pendingBinaries.Count -gt 0) {
        $binary = $pendingBinaries.Dequeue()
        if (-not $processedBinaries.Add($binary)) {
            continue
        }

        Write-Host "Scanning runtime dependencies: $([System.IO.Path]::GetFileName($binary))"
        $dependencies = & $ldd.Source $binary 2>&1
        if ($LASTEXITCODE -ne 0 -or ($dependencies -match "not found")) {
            throw "Could not resolve runtime dependencies for '$binary'."
        }

        foreach ($line in $dependencies) {
            if ($line -notmatch '=>\s+(?<path>/[^\s]+)\s+\(') {
                continue
            }

            $isRuntimeDependency = $false
            foreach ($runtimeSourceDirUnix in $runtimeSourceDirsUnix) {
                if ($Matches.path.StartsWith(
                        "$runtimeSourceDirUnix/",
                        [System.StringComparison]::OrdinalIgnoreCase
                    )) {
                    $isRuntimeDependency = $true
                    break
                }
            }
            if (-not $isRuntimeDependency) {
                continue
            }

            $dependencyUnixPath = $Matches.path
            $dependencyPath = (& $cygpath.Source -w $dependencyUnixPath).Trim()
            if ($LASTEXITCODE -ne 0) {
                throw "Could not convert runtime dependency '$dependencyUnixPath' to a Windows path."
            }
            if (-not (Test-Path -LiteralPath $dependencyPath)) {
                continue
            }

            $dependencyName = [System.IO.Path]::GetFileName($dependencyPath)
            $bundledPath = Join-Path $portableDir $dependencyName
            $needsCopy = -not [string]::Equals(
                $dependencyPath,
                $bundledPath,
                [System.StringComparison]::OrdinalIgnoreCase
            )
            $isNewDependency = $copiedRuntimeDependencies.Add($dependencyName)
            if ($needsCopy -and $isNewDependency -and -not (Test-Path -LiteralPath $bundledPath)) {
                Copy-Item -LiteralPath $dependencyPath -Destination $bundledPath -Force
            }
            if ($dependencyName.EndsWith(".dll", [System.StringComparison]::OrdinalIgnoreCase)) {
                $pendingBinaries.Enqueue($bundledPath)
            }
        }
    }
}

$qtPrefix = Split-Path (Split-Path $windeployqt.Source -Parent) -Parent
$licenseSource = Join-Path $qtPrefix "share\licenses"
if (-not (Test-Path -LiteralPath $licenseSource)) {
    throw "Qt third-party license notices were not found at '$licenseSource'."
}
$licenseTarget = Join-Path $portableDir "licenses"
New-Item -ItemType Directory -Path $licenseTarget | Out-Null
Copy-Item -Path (Join-Path $licenseSource "*") -Destination $licenseTarget -Recurse -Force
Copy-Item -LiteralPath (Join-Path $PSScriptRoot "THIRD_PARTY_NOTICES.txt") -Destination $portableDir

$portableArchive = Join-Path $distDir "attack-shark-x11-windows-portable.zip"
if (Test-Path -LiteralPath $portableArchive) {
    Remove-Item -LiteralPath $portableArchive -Force
}

Compress-Archive -Path (Join-Path $portableDir "*") -DestinationPath $portableArchive -CompressionLevel Optimal
if (-not (Test-Path -LiteralPath $portableArchive)) {
    throw "Creating the portable archive failed."
}

& $isccExecutable "/DAppVersion=$version" $issPath
if ($LASTEXITCODE -ne 0) {
    throw "Inno Setup failed with exit code $LASTEXITCODE."
}

Write-Output "Portable app folder: $portableDir"
Write-Output "Portable archive:    $portableArchive"
Write-Output "Installer:           $(Join-Path $distDir "attack-shark-x11-windows-installer.exe")"
