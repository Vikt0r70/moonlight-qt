<#
.SYNOPSIS
    Fetches the fonts of the RentaPC look into a folder and writes the resource file that compiles them in.

.DESCRIPTION
    The fonts keep their own licences and are never committed. Each file is checked against its SHA-256;
    the files are checked rather than the zips, because their maker may repack a zip. A file whose bytes
    differ stops the build: compare the new files with the maker's release notes and change the SHA-256
    here in a reviewed commit.

.PARAMETER OutDir
    Where the six font files, the two licence texts and look-fonts.qrc go.
#>
param(
    [Parameter(Mandatory = $true)]
    [string]$OutDir
)

Set-StrictMode -Version 3.0
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
Add-Type -AssemblyName System.IO.Compression.FileSystem

$zips = @(
    @{
        Url   = 'https://api.fontshare.com/v2/fonts/download/satoshi'
        Files = @(
            @{ Entry = 'Satoshi_Complete/Fonts/OTF/Satoshi-Regular.otf'; Sha256 = '711c6243cdc5431f9cc966e4de18bfb940365bad81acffd1e7948dbe3f254386' },
            @{ Entry = 'Satoshi_Complete/Fonts/OTF/Satoshi-Medium.otf'; Sha256 = '93330866d109f6b2e298748958ec6fa4010cacef586783f281a0b268cab7fc6e' },
            @{ Entry = 'Satoshi_Complete/Fonts/OTF/Satoshi-Bold.otf'; Sha256 = '50e4f9b7c1864c50761d729d6001bfac708c80457fa6fc41559a8ab1bd2573ff' },
            @{ Entry = 'Satoshi_Complete/License/FFL.txt'; Sha256 = '145e7fe2429a3336ba215c070ef722000e01348a3e1baaa127e871bb5012f554' }
        )
    },
    @{
        Url   = 'https://api.fontshare.com/v2/fonts/download/cabinet-grotesk'
        Files = @(
            @{ Entry = 'CabinetGrotesk_Complete/Fonts/OTF/CabinetGrotesk-Extrabold.otf'; Sha256 = '466230933dfcda58406cc3bbdb3e3fbb88c6218821681565cd888efc16b1b389' }
        )
    },
    @{
        Url   = 'https://github.com/vercel/geist-font/releases/download/v1.10.0/geist-font-v1.10.0.zip'
        Files = @(
            @{ Entry = 'geist-font/GeistMono/ttf/GeistMono-Regular.ttf'; Sha256 = '73abdbd4a4ec5fbe687fe01a6dd4e6113d8586cf70fa8b1649c954241db5a880' },
            @{ Entry = 'geist-font/GeistMono/ttf/GeistMono-Medium.ttf'; Sha256 = 'dabddae108229b0e8e7602d27039bd86dd44ac051f920d76d71143399562e3b0' },
            @{ Entry = 'geist-font/OFL.txt'; Sha256 = '021caa749f89fecd7c2e40a50499de29e84d2bc19251659b47d499c2fbfffc17' }
        )
    }
)

function Test-Sha256 {
    param([string]$Path, [string]$Sha256)
    return (Test-Path -LiteralPath $Path) -and
        ((Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash.ToLower() -eq $Sha256)
}

New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
$OutDir = (Resolve-Path -LiteralPath $OutDir).Path

foreach ($zip in $zips) {
    $wanted = @($zip.Files | Where-Object {
            -not (Test-Sha256 -Path (Join-Path $OutDir (Split-Path -Leaf $_.Entry)) -Sha256 $_.Sha256)
        })
    if ($wanted.Count -eq 0) { continue }

    $zipPath = Join-Path $OutDir 'download.zip'
    Write-Host "Downloading $($zip.Url)"
    Invoke-WebRequest -Uri $zip.Url -OutFile $zipPath -UseBasicParsing
    $archive = [System.IO.Compression.ZipFile]::OpenRead($zipPath)
    try {
        # Only the named entries are read out, each to a file name chosen here.
        foreach ($file in $wanted) {
            $entry = $archive.GetEntry($file.Entry)
            if ($null -eq $entry) { throw "$($zip.Url) holds no $($file.Entry)" }
            $target = Join-Path $OutDir (Split-Path -Leaf $file.Entry)
            [System.IO.Compression.ZipFileExtensions]::ExtractToFile($entry, $target, $true)
            if (-not (Test-Sha256 -Path $target -Sha256 $file.Sha256)) {
                $actual = (Get-FileHash -LiteralPath $target -Algorithm SHA256).Hash.ToLower()
                Remove-Item -LiteralPath $target -Force
                throw "$($file.Entry) SHA-256 mismatch: expected $($file.Sha256), got $actual (refusing a changed or corrupted download)"
            }
        }
    }
    finally {
        $archive.Dispose()
        Remove-Item -LiteralPath $zipPath -Force
    }
}

$fonts = @($zips.Files | ForEach-Object { Split-Path -Leaf $_.Entry } | Where-Object { $_ -notlike '*.txt' })
$qrc = @('<RCC>', '    <qresource prefix="/seathub/look">') +
    @($fonts | ForEach-Object { "        <file>$_</file>" }) +
    @('    </qresource>', '</RCC>', '')
[System.IO.File]::WriteAllText((Join-Path $OutDir 'look-fonts.qrc'), ($qrc -join "`n"))
Write-Host "Look fonts: $($fonts.Count) files in $OutDir"
