# Reproducible WebView2 static loader for the x64 Windows build.
$ErrorActionPreference = 'Stop'
$version = '1.0.4402.50'
$hash = 'CE932A5FC2E49A050839434EEC3D31F8FF0B7CB8E2FFCC79CB541B256F4B1F2B'
$cache = Join-Path $PSScriptRoot '..\build'
New-Item -ItemType Directory -Force $cache | Out-Null
$archive = Join-Path $cache webview.zip
if (!(Test-Path -LiteralPath $archive) -or (Get-FileHash $archive).Hash -ne $hash) {
    curl.exe --fail --location --retry 3 "https://api.nuget.org/v3-flatcontainer/microsoft.web.webview2/$version/microsoft.web.webview2.$version.nupkg" -o $archive
    if ($LASTEXITCODE -or (Get-FileHash $archive).Hash -ne $hash) { throw 'WebView2 package verification failed' }
}
$dest = Join-Path $cache webview
New-Item -ItemType Directory -Force $dest | Out-Null
tar.exe -xf $archive -C $dest build/native/include/WebView2.h build/native/x64/WebView2LoaderStatic.lib LICENSE.txt NOTICE.txt
if ($LASTEXITCODE) { throw 'WebView2 extraction failed' }
