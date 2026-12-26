# Compares the texts marked with tr() or mark() in the source with the catalogs in
# src/i18n/lang_*.cpp: reports missing, stale and duplicate entries. Exit code 1 if any.
#
# Needed because a missing translation is no compile error -- the program silently shows the
# English source text instead.

$root = Split-Path $PSScriptRoot
$literal = 'L"(?:[^"\\]|\\.)*"'
$text = "$literal(?:\s*$literal)*"

# The compiler joins adjacent literals, so do the same.
function Join-Literal([string]$s) {
    -join ([regex]::Matches($s, $literal) | ForEach-Object { $_.Value.Substring(2, $_.Value.Length - 3) })
}

$used = [System.Collections.Generic.HashSet[string]]::new()
Get-ChildItem "$root/src", "$root/tools" -Recurse -Include *.cpp, *.h |
    Where-Object { $_.Directory.Name -ne 'i18n' } |
    ForEach-Object {
        foreach ($m in [regex]::Matches((Get-Content $_ -Raw -Encoding utf8), "\b(?:tr|mark)\(\s*($text)")) {
            [void]$used.Add((Join-Literal $m.Groups[1].Value))
        }
    }

$problems = 0
foreach ($file in Get-ChildItem "$root/src/i18n/lang_*.cpp") {
    $have = [System.Collections.Generic.HashSet[string]]::new()
    foreach ($m in [regex]::Matches((Get-Content $file -Raw -Encoding utf8), "\{\s*($text),\s*$text\s*\}")) {
        $key = Join-Literal $m.Groups[1].Value
        if (-not $have.Add($key)) { "$($file.Name): duplicate: $key"; $problems++ }
        elseif (-not $used.Contains($key)) { "$($file.Name): stale: $key"; $problems++ }
    }
    foreach ($key in $used) {
        if (-not $have.Contains($key)) { "$($file.Name): missing: $key"; $problems++ }
    }
    "$($file.Name): $($have.Count) entries, $($used.Count) texts in the source"
}
exit [int]($problems -gt 0)
