param([Parameter(Mandatory=$true)][string]$Exe,[Parameter(Mandatory=$true)][string]$Output)
$ErrorActionPreference='Stop'
$Exe=(Resolve-Path $Exe).Path
New-Item -ItemType Directory -Path $Output -Force | Out-Null
$Output=(Resolve-Path $Output).Path
$root=Join-Path $env:RUNNER_TEMP ("packout-"+[guid]::NewGuid())
New-Item -ItemType Directory -Path $root | Out-Null
function Put($p,$s){[IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($p))|Out-Null;[IO.File]::WriteAllText($p,$s)}
function Check($v,$msg){if(!$v){throw "FAIL: $msg"};Write-Host "PASS: $msg"}
function Run([string[]]$a,[int]$code=0){
    $q=@();foreach($v in $a){$q+=('"'+$v.Replace('"','\"')+'"')}
    $p=Start-Process -FilePath $Exe -ArgumentList $q -PassThru
    if(!$p.WaitForExit(30000)){Stop-Process -Id $p.Id -Force;throw "Timeout: $a"}
    Check ($p.ExitCode -eq $code) "exit $($p.ExitCode): $a"
}
try {
    $a=Join-Path $root 'copy\A';$b=Join-Path $root 'copy\B'
    Put "$a\first.txt" 'one';Put "$a\Sub\hidden.txt" 'hidden';[IO.File]::SetAttributes("$a\Sub\hidden.txt",[IO.FileAttributes]::Hidden)
    Put "$b\second.txt" 'two'
    Run @('--batch-copy',$a,$b)
    Check ((Get-Content "$root\copy\first.txt" -Raw) -eq 'one') 'copy first'
    Check ((Get-Content "$root\copy\second.txt" -Raw) -eq 'two') 'copy second'
    Check ([IO.File]::Exists("$root\copy\Sub\hidden.txt")) 'hidden file copied'
    Check ([IO.File]::Exists("$a\Sub\hidden.txt")) 'copy source retained'
    $a=Join-Path $root 'move\A';$b=Join-Path $root 'move\B'
    Put "$a\m.txt" 'one';Put "$a\Sub\n.txt" 'two';Put "$b\z.txt" 'three'
    Run @('--batch-autodel',$a,$b)
    Check (!(Test-Path -LiteralPath $a) -and !(Test-Path -LiteralPath $b)) 'both source folders removed'
    Check ((Get-Content "$root\move\Sub\n.txt" -Raw) -eq 'two') 'move preserves hierarchy'
    $a=Join-Path $root 'duplicate\A'
    Put "$a\same.txt" 'equal';Put "$root\duplicate\same.txt" 'equal';Put "$a\diff.txt" 'new';Put "$root\duplicate\diff.txt" 'old'
    Run @('--autodel','--conflict=dedup',$a)
    Check (!(Test-Path -LiteralPath $a)) 'confirmed duplicates and moved originals removed'
    Check ((Get-Content "$root\duplicate\diff (1).txt" -Raw) -eq 'new') 'different content renamed'
    $a=Join-Path $root 'take\A';$b=Join-Path $root 'take\B'
    Put "$a\photo.jpg" 'root';Put "$a\B\D\photo.jpg" 'deep';Put "$a\C\photo.jpg" 'shallow';Put "$a\B\photo.jpg" 'mid';Put "$a\photo (1).jpg" 'reserved';Put "$b\photo.jpg" 'other';Put "$b\other.jpg" 'root'
    Run @('--takeout','--name=original',$a)
    Check ((Get-Content "$root\take\A (TakeOut)\photo (1).jpg" -Raw) -eq 'reserved') 'original names reserved'
    Check ((Get-Content "$root\take\A (TakeOut)\photo (2).jpg" -Raw) -eq 'mid') 'DFS conflict order'
    Run @('--takeout','--name=shallow',$a)
    Check ([IO.File]::Exists("$root\take\A (TakeOut) (1)\B_D_photo.jpg")) 'BFS relative name'
    Run @('--batch-takeout','--name=path','--merge','--dedup',$a,$b)
    $out="$root\take\A and 1 folders (TakeOut)"
    Check ([IO.File]::Exists("$out\A_photo.jpg")) 'merge folder naming'
    Check (![IO.File]::Exists("$out\B_other.jpg")) 'cross-name duplicate skipped'
    Check ([IO.File]::Exists("$out\B_photo.jpg")) 'distinct content retained'
    $a=Join-Path $root 'failure\A';$b=Join-Path $root 'failure\B';Put "$a\locked.txt" 'locked';Put "$b\good.txt" 'good'
    $lock=[IO.File]::Open("$a\locked.txt",[IO.FileMode]::Open,[IO.FileAccess]::ReadWrite,[IO.FileShare]::None)
    try{Run @('--batch-autodel',"--report=$Output\failure.txt",$a,$b) 1}finally{$lock.Dispose()}
    Check ([IO.File]::Exists("$a\locked.txt")) 'failed source preserved'
    Check ([IO.File]::Exists("$root\failure\good.txt")) 'next folder continues'
    $shell='Registry::HKEY_LOCAL_MACHINE\Software\Classes\Directory\shell'
    try{
        Run @('--install')
        foreach($name in @('AutoDel','Copy','TakeOut')){
            $key="$shell\PackOut.$name"
            Check ((Get-Item $key).GetValue('MultiSelectModel') -eq 'Player') "$name Player"
            $id=(Get-Item "$key\command").GetValue('DelegateExecute')
            Check ($id -match '^\{[0-9A-Fa-f-]+\}$') "$name DelegateExecute"
            Check (Test-Path "Registry::HKEY_LOCAL_MACHINE\Software\Classes\CLSID\$id\LocalServer32") "$name local server"
        }
    }finally{Run @('--uninstall')}
    'PASS' | Set-Content "$Output\report.txt"
}finally{Remove-Item -LiteralPath $root -Recurse -Force -ErrorAction SilentlyContinue}
