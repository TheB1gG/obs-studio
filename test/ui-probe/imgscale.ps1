<#
	Scales and crops the grabs the UI probe writes, so a tall page is readable in one image and a wide dialog
	fits the screen. The probe writes device pixels (a QWidget::grab() at 200% scaling is twice the logical
	size), which is why a full-page grab arrives at ~3000 px and has to be scaled before it is inspected.

	  pwsh -NoProfile -File test/ui-probe/imgscale.ps1 -In out-stream -Scale 0.4
	  pwsh -NoProfile -File test/ui-probe/imgscale.ps1 -In out-stream -Scale 0.5 -CropX 0 -CropY 60 -CropW 1498 -CropH 1380
	  pwsh -NoProfile -File test/ui-probe/imgscale.ps1 -In pick0 -Out pick0-crop -CropX 620 -CropY 0 -CropW 878 -CropH 1200

	Writes s-<In>.png by default, or <Out>.png with -Out, next to the source in -Dir.
#>
param(
	[Parameter(Mandatory = $true)][string]$In,
	[double]$Scale = 1.0,
	[int]$CropX = -1, [int]$CropY = -1, [int]$CropW = 0, [int]$CropH = 0,
	[string]$Out = '',
	[string]$Dir = ''
)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing

if (-not $Dir) { $Dir = Join-Path (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path 'scratch\tmp\uishots' }
$srcPath = Join-Path $Dir "$In.png"
if (-not (Test-Path -LiteralPath $srcPath)) { throw "no such grab: $srcPath" }
$dstPath = Join-Path $Dir $(if ($Out) { "$Out.png" } else { "s-$In.png" })

$img = [System.Drawing.Image]::FromFile($srcPath)
"src $In = $($img.Width) x $($img.Height)"

if ($CropX -ge 0) {
	$stage = New-Object System.Drawing.Bitmap ($CropW, $CropH)
	$g = [System.Drawing.Graphics]::FromImage($stage)
	$srcRect = New-Object System.Drawing.Rectangle ($CropX, $CropY, $CropW, $CropH)
	$dstRect = New-Object System.Drawing.Rectangle (0, 0, $CropW, $CropH)
	$g.DrawImage($img, $dstRect, $srcRect, [System.Drawing.GraphicsUnit]::Pixel)
	$g.Dispose()
	$img.Dispose()
	$img = $stage
	"crop -> $($img.Width) x $($img.Height)"
}

if ($Scale -ne 1.0) {
	$w = [int]($img.Width * $Scale)
	$h = [int]($img.Height * $Scale)
	$bmp = New-Object System.Drawing.Bitmap ($w, $h)
	$g = [System.Drawing.Graphics]::FromImage($bmp)
	$g.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
	$g.PixelOffsetMode = [System.Drawing.Drawing2D.PixelOffsetMode]::HighQuality
	$g.DrawImage($img, 0, 0, $w, $h)
	$g.Dispose()
	$img.Dispose()
	$img = $bmp
	"scaled -> $w x $h"
}

$img.Save($dstPath, [System.Drawing.Imaging.ImageFormat]::Png)
$img.Dispose()
"$dstPath  $((Get-Item -LiteralPath $dstPath).Length) bytes"
