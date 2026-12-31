# Adds the folder of the bitsquash command to the PATH of the current user, or takes it off again.
# The installer uses this because its own strings are too short for some PATH values.
param(
    [Parameter(Mandatory)][ValidateSet('Install', 'Uninstall')][string]$Mode,
    [Parameter(Mandatory)][string]$Folder,
    [string]$Key = 'Environment' # Tests use a key of their own.
)
$ErrorActionPreference = 'Stop'
$registry = [Microsoft.Win32.Registry]::CurrentUser.CreateSubKey($Key)
try {
    # Entries such as %USERPROFILE%\bin must stay as they are written.
    $current = [string]$registry.GetValue('Path', '', [Microsoft.Win32.RegistryValueOptions]::DoNotExpandEnvironmentNames)
    $kind = [Microsoft.Win32.RegistryValueKind]::ExpandString
    if ($registry.GetValueNames() -contains 'Path') { $kind = $registry.GetValueKind('Path') }
    $wanted = $Folder.TrimEnd('\')
    $present = @($current -split ';' | Where-Object { $_.TrimEnd('\') -eq $wanted }).Count -gt 0
    if ($Mode -eq 'Install' -and -not $present) {
        $value = if ($current) { $current.TrimEnd(';') + ';' + $wanted } else { $wanted }
        $registry.SetValue('Path', $value, $kind)
    } elseif ($Mode -eq 'Uninstall' -and $present) {
        $value = @($current -split ';' | Where-Object { $_.TrimEnd('\') -ne $wanted }) -join ';'
        if ($value) { $registry.SetValue('Path', $value, $kind) } else { $registry.DeleteValue('Path') }
    }
} finally {
    $registry.Close()
}
