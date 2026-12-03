param([Parameter(Mandatory=$true)][string]$Exe,[Parameter(Mandatory=$true)][string]$Output,[string]$ComClient)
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
    $a=Join-Path $root 'nested\A'
    Put "$a\A\one.txt" 'one';Put "$a\A\Sub\two.txt" 'two';Put "$a\outer.txt" 'outer';Put "$a\A\A\deep.txt" 'deep'
    Run @('--autodel',$a)
    Check ((Get-Content "$a\one.txt" -Raw) -eq 'one') 'same-name inner folder promoted'
    Check ((Get-Content "$a\Sub\two.txt" -Raw) -eq 'two') 'nested subtree preserved'
    Check ((Get-Content "$a\A\deep.txt" -Raw) -eq 'deep') 'triple nesting reduced by exactly one level'
    Check ((Get-Content "$root\nested\outer.txt" -Raw) -eq 'outer') 'other outer children promoted'
    Check (!(Test-Path "$a\A\one.txt") -and !(Test-Path "$a\A\A")) 'empty old levels removed'
    $a=Join-Path $root 'nested-copy\A'
    Put "$a\A\file.txt" 'copy'
    Run @('--copy','--folder-conflict=merge',$a)
    Check ((Get-Content "$root\nested-copy\A (1)\file.txt" -Raw) -eq 'copy') 'same-name Copy uses separate destination'
    Check ((Get-Content "$a\A\file.txt" -Raw) -eq 'copy') 'same-name Copy leaves original'
    $a=Join-Path $root 'nested-locked\A'
    Put "$a\locked.txt" 'outer';Put "$a\A\locked.txt" 'inner'
    $lock=[IO.File]::Open("$a\locked.txt",[IO.FileMode]::Open,[IO.FileAccess]::ReadWrite,[IO.FileShare]::None)
    try{Run @('--autodel','--conflict=replace',"--report=$Output\nested-locked.txt",$a) 1}finally{$lock.Dispose()}
    Check ((Get-Content "$a\locked.txt" -Raw) -eq 'outer') 'failed outer file never overwritten'
    Check ((Get-Content "$a\locked (1).txt" -Raw) -eq 'inner') 'inner file preserved by rename'
    $a=Join-Path $root 'recursive\Folder'
    Put "$a\Folder1\Folder2\1.txt" 'one';Put "$a\Folder1\Folder2\Folder3\2.txt" 'two'
    [void][IO.Directory]::CreateDirectory("$a\Folder1\Folder2\Empty")
    Run @('--autodel','--recursive-target',$a)
    Check (!(Test-Path -LiteralPath $a)) 'recursive AutoDel removes outer wrapper'
    Check ((Get-Content "$root\recursive\1.txt" -Raw) -eq 'one') 'recursive file placed above outer root'
    Check ((Get-Content "$root\recursive\Folder3\2.txt" -Raw) -eq 'two') 'recursive keeps branch hierarchy'
    Check (Test-Path -LiteralPath "$root\recursive\Empty") 'recursive preserves empty directory'
    $a=Join-Path $root 'recursive-locked\Folder'
    Put "$a\Folder1\Folder2\locked.txt" 'locked';Put "$a\Folder1\Folder2\Sub\good.txt" 'good'
    $lock=[IO.File]::Open("$a\Folder1\Folder2\locked.txt",[IO.FileMode]::Open,[IO.FileAccess]::ReadWrite,[IO.FileShare]::None)
    try{Run @('--autodel','--recursive-target',"--report=$Output\recursive-locked.txt",$a) 1}finally{$lock.Dispose()}
    Check (Test-Path -LiteralPath "$a\Folder1\Folder2\locked.txt") 'recursive failed file retains wrapper chain'
    Check (Test-Path -LiteralPath "$a\Folder1\Folder2\Sub") 'recursive failure retains old directory structure'
    Check ((Get-Content "$root\recursive-locked\Sub\good.txt" -Raw) -eq 'good') 'recursive other file succeeds'
    $a=Join-Path $root 'recursive-copy\Folder';Put "$a\Folder1\Folder2\1.txt" 'one';Put "$a\Folder1\Folder2\Sub\2.txt" 'two'
    Run @('--copy','--recursive-target',$a)
    Check (Test-Path -LiteralPath "$a\Folder1\Folder2\Sub\2.txt") 'recursive Copy retains original'
    Check ((Get-Content "$root\recursive-copy\1.txt" -Raw) -eq 'one') 'recursive Copy output above outer root'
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
    $a=Join-Path $root 'long\A'
    $longRel=('a'*130)+'\'+('b'*130)+'\Music.flac'
    Put "$a\$longRel" 'long path'
    Run @('--takeout','--name=path',"--report=$Output\long.txt",$a)
    $longFile=Get-ChildItem -LiteralPath "$root\long\A (TakeOut)" -Force -File
    Check ($longFile.Name.EndsWith('Music.flac') -and $longFile.Name.Length -le 255) 'long output preserves file name suffix'
    Check ((Get-Content "$Output\long.txt" -Raw) -match 'WARNING=1') 'truncation warning'
    $a=Join-Path $root 'cancel\A'
    for($i=0;$i -lt 1800;$i++){Put "$a\f$i.txt" "file$i"}
    $p=Start-Process -FilePath $Exe -ArgumentList @('--batch-autodel',('"--report='+$Output+'\cancel.txt"'),('"'+$a+'"')) -PassThru
    try{
        $closed=$false
        for($i=0;$i -lt 200 -and !$p.HasExited;$i++){
            $p.Refresh()
            if($p.MainWindowHandle -ne 0){$closed=$p.CloseMainWindow();if($closed){break}}
            Start-Sleep -Milliseconds 10
        }
        Check $closed 'close progress window'
        Check ($p.WaitForExit(30000)) 'cancel completes'
        Check ($p.ExitCode -eq 2) 'cancel exit code'
        for($i=0;$i -lt 1800;$i++){
            $src="$a\f$i.txt";$dst="$root\cancel\f$i.txt"
            if([IO.File]::Exists($src)){$actual=[IO.File]::ReadAllText($src)}
            elseif([IO.File]::Exists($dst)){$actual=[IO.File]::ReadAllText($dst)}
            else{throw "lost file $i"}
            if($actual -ne "file$i"){throw "changed file $i"}
        }
        Check $true 'cancel preserved every file'
        Check (@(Get-ChildItem "$root\cancel" -Recurse -Force -Filter '.PackOut-*.tmp').Count -eq 0) 'no partial temp file'
    }finally{if(!$p.HasExited){Stop-Process -Id $p.Id -Force}}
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
        if($ComClient){
            $comRoot=Join-Path $root 'com'
            for($i=0;$i -lt 120;$i++){Put "$comRoot\D$i\out$i.txt" "value$i"}
            $cp=Start-Process -FilePath (Resolve-Path $ComClient).Path -ArgumentList @(('"'+$comRoot+'"'),'120') -PassThru
            if(!$cp.WaitForExit(60000)){Stop-Process -Id $cp.Id -Force;throw 'COM activation timeout'}
            Check ($cp.ExitCode -eq 0) 'COM activation and selection'
            $until=(Get-Date).AddSeconds(60)
            do{
                $complete=$true
                for($i=0;$i -lt 120;$i++){if(![IO.File]::Exists("$comRoot\out$i.txt")){$complete=$false;break}}
                if(!$complete){Start-Sleep -Milliseconds 200}
            }while(!$complete -and (Get-Date) -lt $until)
            Check $complete 'COM processed all 120 folders'
            for($i=0;$i -lt 120;$i++){
                if([IO.File]::ReadAllText("$comRoot\out$i.txt") -ne "value$i" -or ![IO.File]::Exists("$comRoot\D$i\out$i.txt")){throw "COM file mismatch $i"}
            }
            Check $true 'COM copied all contents and retained sources'
        }
    }finally{Run @('--uninstall')}
    'PASS' | Set-Content "$Output\report.txt"
}finally{Remove-Item -LiteralPath $root -Recurse -Force -ErrorAction SilentlyContinue}
