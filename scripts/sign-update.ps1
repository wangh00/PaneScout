using namespace System.Security.Cryptography
$ErrorActionPreference = 'Stop'
$exe = Get-Item dist/PaneScout.exe
$version = $exe.VersionInfo.ProductVersion
if ($env:GITHUB_REF_NAME -cne "v$version" -or $exe.Length -gt 16MB) { throw 'Invalid release version or size' }
$notes = Get-Content .cache/notes.md -Encoding utf8
$bullets = @{ en = @(); zh = @() }
foreach ($line in $notes) {
    if ($line -eq '### English') { $lang = 'en'; continue }
    if ($line -eq '### 中文说明') { $lang = 'zh'; continue }
    if ($line.StartsWith('- ') -and $lang) {
        $bullets[$lang] += '• ' + $line.Substring(2).Replace('**','').Replace('`','')
    }
}
if (!$bullets.en -or !$bullets.zh) { throw 'Missing bilingual release notes' }
$payload = [ordered]@{
    product = 'PaneScout'
    version = $version
    size = $exe.Length
    sha256 = (Get-FileHash $exe.FullName -Algorithm SHA256).Hash
    en = $bullets.en -join "`r`n`r`n"
    zh = $bullets.zh -join "`r`n`r`n"
} | ConvertTo-Json -Compress
$key = [ECDsaCng]::new()
try {
    $read = 0
    $key.ImportPkcs8PrivateKey([Convert]::FromBase64String($env:PANESCOUT_UPDATE_KEY), [ref]$read)
    $public = $key.Key.Export([CngKeyBlobFormat]::EccPublicBlob)
    $expected = [IO.File]::ReadAllBytes((Resolve-Path resources/update-key.bin))
    if ([Convert]::ToBase64String($public) -cne [Convert]::ToBase64String($expected)) {
        throw 'Signing key does not match the embedded public key'
    }
    $bytes = [Text.Encoding]::UTF8.GetBytes($payload)
    $signature = $key.SignData($bytes, [HashAlgorithmName]::SHA256, [DSASignatureFormat]::IeeeP1363FixedFieldConcatenation)
    $manifest = @{ payload = $payload; signature = [Convert]::ToBase64String($signature) } | ConvertTo-Json -Compress
    if ([Text.Encoding]::UTF8.GetByteCount($manifest) -gt 64KB) { throw 'Update manifest exceeds 64 KB' }
    Set-Content dist/update.json $manifest -Encoding utf8NoBOM -NoNewline
} finally {
    $key.Dispose()
}
