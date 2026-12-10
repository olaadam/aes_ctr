param([string]$OutputDirectory = '.\data\bench')

$directory = [IO.Path]::GetFullPath($OutputDirectory)
New-Item -ItemType Directory -Force -Path $directory | Out-Null

# Use real writes instead of sparse files, so pipeline measurements include file reads.
$block = [byte[]]::new(1MB)
for ($i = 0; $i -lt $block.Length; $i++) { $block[$i] = [byte](($i * 31 + 7) -band 0xff) }
$sizes = @(
    [pscustomobject]@{ Name = '1MiB'; Bytes = [long](1MB) },
    [pscustomobject]@{ Name = '4MiB'; Bytes = [long](4MB) },
    [pscustomobject]@{ Name = '16MiB'; Bytes = [long](16MB) },
    [pscustomobject]@{ Name = '64MiB'; Bytes = [long](64MB) },
    [pscustomobject]@{ Name = '256MiB'; Bytes = [long](256MB) }
)

foreach ($size in $sizes) {
    $path = Join-Path $directory ("input_{0}.bin" -f $size.Name)
    $stream = [IO.File]::Open($path, [IO.FileMode]::Create, [IO.FileAccess]::Write, [IO.FileShare]::None)
    try {
        $remaining = $size.Bytes
        while ($remaining -gt 0) {
            $count = [int][math]::Min($block.Length, $remaining)
            $stream.Write($block, 0, $count)
            $remaining -= $count
        }
    }
    finally { $stream.Dispose() }
    Write-Output ("Created input: {0} bytes" -f $size.Bytes)
}
