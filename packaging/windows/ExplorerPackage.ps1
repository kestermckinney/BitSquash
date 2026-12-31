param(
    [Parameter(Mandatory = $true)]
    [ValidateSet('Install', 'Uninstall')]
    [string] $Mode
)

$ErrorActionPreference = 'Stop'
if ($Mode -eq 'Install') {
    $package = Join-Path $PSScriptRoot 'BitSquashExplorer.msix'
    Get-AppxPackage -Name 'BitSquash.Explorer' | Remove-AppxPackage
    Add-AppxPackage -Path $package -ExternalLocation $PSScriptRoot -ForceApplicationShutdown
} else {
    Get-AppxPackage -Name 'BitSquash.Explorer' | Remove-AppxPackage
}
