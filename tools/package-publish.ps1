# Puts a finished package in its folder for package-release.ps1. The package that was there comes back when anything
# fails. Dot-source it.

function Restore-Package([string]$Hold) {
    $target = Join-Path $Hold 'to'
    if (-not (Test-Path -LiteralPath $target -PathType Leaf)) { return }
    $to = [IO.File]::ReadAllText($target)
    foreach ($kept in Get-ChildItem -LiteralPath (Join-Path $Hold 'old') -Force) {
        $place = Join-Path $to $kept.Name
        if (Test-Path -LiteralPath $place) { Remove-Item -LiteralPath $place -Recurse -Force }
        Move-Item -LiteralPath $kept.FullName $place
    }
}

function Assert-SameFiles([string]$From, [string]$To, [string[]]$Names) {
    foreach ($name in $Names) {
        $lines = foreach ($folder in $From, $To) {
            $path = Join-Path $folder $name
            if (Test-Path -LiteralPath $path -PathType Container) { (Get-ComponentLines $path) -join "`n" }
            else { (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash }
        }
        if ($lines[0] -cne $lines[1]) { throw "$name in $To is not the file that was checked" }
    }
}

# $Hold keeps the earlier files until the new ones are compared in $To; a run that was cut short is undone by the next one.
function Publish-Package([string]$From, [string]$To, [string]$Hold, [string[]]$Names) {
    Restore-Package $Hold
    if (Test-Path -LiteralPath $Hold) { Remove-Item -LiteralPath $Hold -Recurse -Force }
    $new, $old = 'new', 'old' | ForEach-Object { Join-Path $Hold $_ }
    New-Item -ItemType Directory -Force $To, $new, $old | Out-Null
    foreach ($name in $Names) { Copy-Item -LiteralPath (Join-Path $From $name) $new -Recurse }
    Assert-SameFiles $From $new $Names
    [IO.File]::WriteAllText((Join-Path $Hold 'to'), $To)
    $placed = New-Object System.Collections.Generic.List[string]
    try {
        foreach ($name in $Names) {
            $place = Join-Path $To $name
            if (Test-Path -LiteralPath $place) { Move-Item -LiteralPath $place $old }
            $placed.Add($place)
            Move-Item -LiteralPath (Join-Path $new $name) $place
        }
        Assert-SameFiles $From $To $Names
    } catch {
        $placed | Where-Object { Test-Path -LiteralPath $_ } | ForEach-Object { Remove-Item -LiteralPath $_ -Recurse -Force }
        Restore-Package $Hold
        throw "The package could not be published; $To holds the earlier one: $_"
    }
    Remove-Item -LiteralPath (Join-Path $Hold 'to')
    Remove-Item -LiteralPath $Hold -Recurse -Force
}
