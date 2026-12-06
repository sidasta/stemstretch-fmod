<#
.SYNOPSIS
	Rebuilds studio/TestProject from scratch (headless) and builds its banks.
.DESCRIPTION
	Writes an empty FMOD Studio 2.04 project with VP's skeleton script, copies in the plug-in
	(build/stemstretch.dll and src/stemstretch.plugin.js) and the test stem, fills it with
	studio/populate_test.js and builds the Desktop banks into studio/TestProject/Build/Desktop.
.PARAMETER Stem
	The WAV to stretch (default out/piano60.wav).
#>
param(
	[string]$Stem = "$PSScriptRoot\..\out\piano60.wav",
	[string]$StudioDir = "C:\Program Files\FMOD SoundSystem\FMOD Studio 2.04.00",
	[string]$SkeletonScript = "$PSScriptRoot\..\..\VP\Tools\Audio\new_fmod_project.py",
	[string]$Python = "$PSScriptRoot\..\..\yarg-stem-separator\.venv\Scripts\python.exe"
)
$ErrorActionPreference = "Stop"
$Root = (Resolve-Path "$PSScriptRoot\..").Path
$Project = Join-Path $Root "studio\TestProject"
$Cl = Join-Path $StudioDir "fmodstudiocl.exe"

if (Test-Path $Project) { Remove-Item $Project -Recurse -Force }
& $Python -I $SkeletonScript (Join-Path $Project "StretchTest.fspro") | Out-Null
New-Item -ItemType Directory -Force (Join-Path $Project "Plugins"), (Join-Path $Project "Assets") | Out-Null
Copy-Item (Join-Path $Root "build\stemstretch.dll"), (Join-Path $Root "src\stemstretch.plugin.js") (Join-Path $Project "Plugins")
Copy-Item $Stem (Join-Path $Project "Assets\stem.wav")

& $Cl -script (Join-Path $Root "studio\populate_test.js") (Join-Path $Project "StretchTest.fspro") 2>&1 |
	Where-Object { $_ -match "Scripting|rror" }
Write-Host "--- build"
$out = & $Cl -build -platforms Desktop (Join-Path $Project "StretchTest.fspro") 2>&1
$out | Where-Object { $_ -match "rror|arn|StemStretch|event:" }
Get-ChildItem (Join-Path $Project "Build\Desktop") -File -ErrorAction SilentlyContinue | Select-Object Name, Length
if ($out -match "Build Error") { exit 1 }
