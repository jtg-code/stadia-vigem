[CmdletBinding()]
param (
    [Parameter()][ValidateSet("DEBUG", "RELEASE")][string]$Configuration = "DEBUG",
    [Parameter()][ValidateSet("x86", "x64")][string]$Architecture = "x86",
    [Parameter()][bool]$SkipBuildToolsSetup = $false,
    [Parameter()][switch]$RunTests,
    [Parameter()][switch]$E2E
)

$script:CommonFlags = @("/Zi", "/W4", "/EHsc", "/DWIN32", "/D_UNICODE", "/DUNICODE")
$script:DebugFlags = @( "/Od" )
$script:ReleaseFlags = @("/GL", "/O2")

# Runs a native tool and aborts the whole build with exit code 1 when it fails.
function Invoke-Native {
    param (
        [string]$File,
        [string[]]$Arguments
    )

    & $File @Arguments

    if ($LASTEXITCODE -ne 0) {
        Write-Host "*** ${File} failed with exit code $LASTEXITCODE ***"
        exit 1
    }
}

function Import-Prerequisites {

    if ($SkipBuildToolsSetup -eq $true) {
        return
    }

    if (Get-Module -ListAvailable -Name VSSetup) {
        Update-Module -Name VSSetup
    } else {
        Install-Module -Name VSSetup -Scope CurrentUser -Force
    }

    Import-Module -Name VSSetup

    if (Get-Module -ListAvailable -Name WintellectPowerShell) {
        Update-Module -Name WintellectPowerShell
    } else {
        Install-Module -Name WintellectPowerShell -Scope CurrentUser -Force
    }

    Import-Module -Name WintellectPowerShell
}

function Invoke-BuildTools {
    param (
        $Architecture
    )
    
    if ($SkipBuildToolsSetup -eq $true) {
        return
    }

    $latestVsInstallationInfo = Get-VSSetupInstance -All | Sort-Object -Property InstallationVersion -Descending | Select-Object -First 1
    
    Invoke-CmdScript "$($latestVsInstallationInfo.InstallationPath)\VC\Auxiliary\Build\vcvarsall.bat" $Architecture
}

function Invoke-Build-libstadia {
    param (
        $Architecture
    )

    $OutputName = "libstadia-$Architecture.lib"
    $Flags = If ($Configuration -eq "DEBUG") {$script:DebugFlags} else {$script:ReleaseFlags}

    $StopWatch = New-Object -TypeName System.Diagnostics.Stopwatch

    Write-Host "*** ${OutputName}: Build started ***"
    Write-Host

    $StopWatch.Start()

    Invoke-Native "cl.exe" (@("/c") + $Flags + $CommonFlags + @("/Ilibstadia/include", "/Foobj/libstadia/", "libstadia/src/*.c"))
    Invoke-Native "lib.exe" @("/out:bin/$OutputName", "obj/libstadia/*.obj")

    $StopWatch.Stop()

    Write-Host
    Write-Host "*** ${OutputName}: Build finished in $($StopWatch.Elapsed) ***"
}

function Invoke-Build-Stadia-Tester {
    param (
        $Architecture
    )

    $OutputName = "stadia-tester-$Architecture.exe"
    $Flags = If ($Configuration -eq "DEBUG") {$script:DebugFlags} else {$script:ReleaseFlags}

    $StopWatch = New-Object -TypeName System.Diagnostics.Stopwatch

    Write-Host "*** ${OutputName}: Build started ***"
    Write-Host

    $StopWatch.Start()

    Invoke-Native "cl.exe" ($Flags + $CommonFlags + @("/Ilibstadia/include", "/Foobj/stadia-tester/", "/Febin/$OutputName", "stadia-tester/src/*.c", "User32.lib"))

    $StopWatch.Stop()

    Write-Host
    Write-Host "*** ${OutputName}: Build finished in $($StopWatch.Elapsed) ***"
}

function Invoke-Build-Stadia-ViGEm {
    param (
        $Architecture
    )

    $OutputName = "stadia-vigem-$Architecture.exe"
    $Flags = If ($Configuration -eq "DEBUG") {$script:DebugFlags} else {$script:ReleaseFlags}
    $LibraryPath = "bin/libstadia-$Architecture.lib"

    $StopWatch = New-Object -TypeName System.Diagnostics.Stopwatch

    Write-Host "*** ${OutputName}: Build started ***"
    Write-Host

    $StopWatch.Start()

    Invoke-Native "rc.exe" @("/foobj/stadia-vigem/stadia-vigem.res", "stadia-vigem/res/res.rc")
    Invoke-Native "cl.exe" ($Flags + $CommonFlags + @("/Ilibstadia/include", "/IViGEmClient/include", "/Istadia-vigem/include", "/Foobj/stadia-vigem/", "/Febin/$OutputName", "ViGEmClient/src/*.cpp", "obj/stadia-vigem/stadia-vigem.res", "stadia-vigem/core/*.c", "stadia-vigem/src/*.c", $LibraryPath))

    $StopWatch.Stop()

    Write-Host
    Write-Host "*** ${OutputName}: Build finished in $($StopWatch.Elapsed) ***"
}

# Builds one test executable per tests/test_*.c into bin/tests/. Each test links
# stadia-vigem/core/*.c and libstadia. Extra sources can be requested in the
# first line of a test file: "// LINK: <file> <file> ..." (paths relative to the repo).
function Invoke-Build-Tests {
    param (
        $Architecture
    )

    $Flags = If ($Configuration -eq "DEBUG") {$script:DebugFlags} else {$script:ReleaseFlags}
    $LibraryPath = "bin/libstadia-$Architecture.lib"

    New-Item -Path "bin/tests" -ItemType Directory -Force > $null

    $TestFiles = @(Get-ChildItem -Path "tests" -Filter "test_*.c" -File -ErrorAction SilentlyContinue | Sort-Object -Property Name)

    if ($TestFiles.Count -eq 0) {
        Write-Host "*** No tests found in tests/ ***"
        return
    }

    foreach ($TestFile in $TestFiles) {
        $Name = $TestFile.BaseName
        $OutputName = "$Name-$Architecture.exe"
        $ObjDir = "obj/tests/$Name-$Architecture"
        New-Item -Path $ObjDir -ItemType Directory -Force > $null

        $Extra = @()
        $FirstLine = Get-Content -Path $TestFile.FullName -TotalCount 1
        if ($FirstLine -match '^//\s*LINK:\s*(.+)$') {
            $Extra = @($Matches[1].Trim() -split '\s+')
        }

        Write-Host "*** ${OutputName}: Build started ***"
        Invoke-Native "cl.exe" ($Flags + $CommonFlags + @("/Ilibstadia/include", "/IViGEmClient/include", "/Istadia-vigem/include", "/Itests", "/Fo$ObjDir/", "/Febin/tests/$OutputName", "tests/$($TestFile.Name)", "stadia-vigem/core/*.c") + $Extra + @($LibraryPath))
    }
}

# Runs every test executable of the given architecture. Exits with 1 on any failure.
# A test that runs longer than $TestTimeoutSeconds (e.g. a deadlock) is killed and counts as failed.
$script:TestTimeoutSeconds = 120

function Invoke-Run-Tests {
    param (
        $Architecture
    )

    $Executables = @(Get-ChildItem -Path "bin/tests" -Filter "test_*-$Architecture.exe" -File -ErrorAction SilentlyContinue | Sort-Object -Property Name)
    $Failed = 0

    foreach ($Executable in $Executables) {
        $StartInfo = New-Object -TypeName System.Diagnostics.ProcessStartInfo
        $StartInfo.FileName = $Executable.FullName
        $StartInfo.UseShellExecute = $false
        $StartInfo.RedirectStandardOutput = $true
        $StartInfo.RedirectStandardError = $true
        $Process = [System.Diagnostics.Process]::Start($StartInfo)
        $StdOut = $Process.StandardOutput.ReadToEndAsync()
        $StdErr = $Process.StandardError.ReadToEndAsync()
        $Finished = $Process.WaitForExit($script:TestTimeoutSeconds * 1000)
        if (-not $Finished) {
            $Process.Kill()
            $Process.WaitForExit()
        }
        Write-Host -NoNewline $StdOut.Result
        Write-Host -NoNewline $StdErr.Result

        if (-not $Finished) {
            Write-Host "*** $($Executable.Name) FAILED (killed after $($script:TestTimeoutSeconds) s) ***"
            $Failed++
        } elseif ($Process.ExitCode -ne 0) {
            Write-Host "*** $($Executable.Name) FAILED (exit code $($Process.ExitCode)) ***"
            $Failed++
        }
    }

    Write-Host "-- Tests: $($Executables.Count - $Failed) passed, $Failed failed --"

    if ($Failed -ne 0) {
        exit 1
    }
}

# End-to-end test (virtual X360 pad via ViGEmBus, read back with XInput): builds
# tests/e2e/macro_e2e.c into bin/tests/ and runs it. Not part of -RunTests and not run in CI.
# Exit code 0 = passed or skipped ("SKIPPED: <reason>"), otherwise the number of failed checks.
function Invoke-Run-E2E {
    param (
        $Architecture
    )

    $Flags = If ($Configuration -eq "DEBUG") {$script:DebugFlags} else {$script:ReleaseFlags}
    $LibraryPath = "bin/libstadia-$Architecture.lib"
    $OutputName = "macro_e2e-$Architecture.exe"
    $ObjDir = "obj/tests/macro_e2e-$Architecture"

    New-Item -Path "bin/tests" -ItemType Directory -Force > $null
    New-Item -Path $ObjDir -ItemType Directory -Force > $null

    $Extra = @()
    $FirstLine = Get-Content -Path "tests/e2e/macro_e2e.c" -TotalCount 1
    if ($FirstLine -match '^//\s*LINK:\s*(.+)$') {
        $Extra = @($Matches[1].Trim() -split '\s+')
    }

    Write-Host "*** ${OutputName}: Build started ***"
    Invoke-Native "cl.exe" ($Flags + $CommonFlags + @("/Ilibstadia/include", "/IViGEmClient/include", "/Istadia-vigem/include", "/Itests", "/Fo$ObjDir/", "/Febin/tests/$OutputName", "tests/e2e/macro_e2e.c", "stadia-vigem/core/*.c") + $Extra + @($LibraryPath))

    & "bin/tests/$OutputName"
    if ($LASTEXITCODE -ne 0) {
        Write-Host "*** $OutputName FAILED (exit code $LASTEXITCODE) ***"
        exit 1
    }
}

# Entry

New-Item -Path "bin" -ItemType Directory -Force > $null
New-Item -Path "obj" -ItemType Directory -Force > $null
New-Item -Path "obj/libstadia" -ItemType Directory -Force > $null
New-Item -Path "obj/stadia-tester" -ItemType Directory -Force > $null
New-Item -Path "obj/stadia-vigem" -ItemType Directory -Force > $null

Import-Prerequisites

Write-Host "-- Build started. Configuration: $Configuration, Architecture: $Architecture --"

if ($Architecture -eq "x86" -Or $Architecture -eq "ALL") {
    Invoke-BuildTools -Architecture "x86"
    Invoke-Build-libstadia -Architecture "x86"
    Invoke-Build-Stadia-Tester -Architecture "x86"
    Invoke-Build-Stadia-ViGEm -Architecture "x86"
    if ($RunTests) {
        Invoke-Build-Tests -Architecture "x86"
        Invoke-Run-Tests -Architecture "x86"
    }
    if ($E2E) {
        Invoke-Run-E2E -Architecture "x86"
    }
}

if ($Architecture -eq "x64" -Or $Architecture -eq "ALL") {
    Invoke-BuildTools -Architecture "x64"
    Invoke-Build-libstadia -Architecture "x64"
    #Invoke-Build-Stadia-Tester -Architecture "x64"
    Invoke-Build-Stadia-ViGEm -Architecture "x64"
    if ($RunTests) {
        Invoke-Build-Tests -Architecture "x64"
        Invoke-Run-Tests -Architecture "x64"
    }
    if ($E2E) {
        Invoke-Run-E2E -Architecture "x64"
    }
}

Write-Host "-- Build completed. --"
