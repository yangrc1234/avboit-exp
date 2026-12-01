# SPDX-License-Identifier: MIT
param([ValidateRange(0,165)][int]$Frame=0)
$runtime = Join-Path (Split-Path -Parent $PSScriptRoot) 'bin'
& (Join-Path $runtime 'avboit_viewer.exe') --stress 24 --smoke-sequence (Join-Path $runtime 'textures/jangafx-plume.avol') --smoke-frame $Frame --smoke-paused
