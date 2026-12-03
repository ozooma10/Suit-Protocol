param([Parameter(Mandatory)][string]$Destination,[Parameter(Mandatory)][string]$StudioLibrary)
$ErrorActionPreference='Stop'
$source=(Resolve-Path (Join-Path $PSScriptRoot 'Data')).Path
$destinationRoot=[IO.Path]::GetFullPath($Destination)
foreach($file in Get-ChildItem -LiteralPath $source -Recurse -File){
    $path=Join-Path $destinationRoot ([IO.Path]::GetRelativePath($source,$file.FullName))
    [IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($path))|Out-Null
    Copy-Item -LiteralPath $file.FullName -Destination $path -Force
}
$plugins=Join-Path $destinationRoot 'SFSE/Plugins'
[IO.Directory]::CreateDirectory($plugins)|Out-Null
Copy-Item -LiteralPath $StudioLibrary -Destination (Join-Path $plugins 'HelmetStudioView.dll') -Force
$review=Join-Path $destinationRoot 'OSF/SuitProtocol/grip-review.osf.json'
if(Test-Path -LiteralPath $review){
    $nodes=Get-Content -LiteralPath $review -Raw|ConvertFrom-Json
    foreach($node in $nodes.nodes){
        if($node.id -like '*.review.*'){$node.stages[0].clips[0].file='OSF/SuitProtocol/Animations/helmet_head_to_held.af'}
    }
    [IO.File]::WriteAllText($review,($nodes|ConvertTo-Json -Depth 32))
}
