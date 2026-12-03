param([Parameter(Mandatory=$true)][string]$Exe,[Parameter(Mandatory=$true)][string]$Output)
$ErrorActionPreference='Stop'
$Exe=(Resolve-Path $Exe).Path
New-Item -ItemType Directory -Path $Output -Force|Out-Null
$Output=(Resolve-Path $Output).Path
$root=Join-Path $env:RUNNER_TEMP ('po-'+[guid]::NewGuid().ToString('N').Substring(0,8))
New-Item -ItemType Directory -Path $root|Out-Null
Add-Type -AssemblyName System.Windows.Forms
Add-Type -AssemblyName System.Drawing
Add-Type -AssemblyName UIAutomationClient
Add-Type -AssemblyName UIAutomationTypes
Add-Type -TypeDefinition @'
using System;
using System.Text;
using System.Collections.Generic;
using System.Runtime.InteropServices;
public static class GUI {
    public delegate bool EnumProc(IntPtr h, IntPtr p);
    [DllImport("user32.dll")] static extern bool EnumWindows(EnumProc f,IntPtr p);
    [DllImport("user32.dll")] static extern bool EnumChildWindows(IntPtr w,EnumProc f,IntPtr p);
    [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr w,out uint p);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr w);
    [DllImport("user32.dll")] public static extern bool IsWindowEnabled(IntPtr w);
    [DllImport("user32.dll")] public static extern bool IsWindow(IntPtr w);
    [DllImport("user32.dll")] public static extern IntPtr GetDlgItem(IntPtr w,int id);
    [DllImport("user32.dll")] public static extern int GetDlgCtrlID(IntPtr w);
    [DllImport("user32.dll",CharSet=CharSet.Unicode)] static extern int GetClassName(IntPtr w,StringBuilder b,int n);
    [DllImport("user32.dll",CharSet=CharSet.Unicode)] static extern int GetWindowText(IntPtr w,StringBuilder b,int n);
    [DllImport("user32.dll",CharSet=CharSet.Unicode,EntryPoint="SendMessageTimeoutW")] static extern IntPtr TextMsg(IntPtr w,uint m,IntPtr a,StringBuilder b,uint f,uint ms,out IntPtr r);
    [DllImport("user32.dll",CharSet=CharSet.Unicode,EntryPoint="SendMessageTimeoutW")] static extern IntPtr SetMsg(IntPtr w,uint m,IntPtr a,string b,uint f,uint ms,out IntPtr r);
    [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr w,uint m,IntPtr a,IntPtr b);
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr w);
    [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr w,int n);
    [DllImport("user32.dll")] static extern bool GetWindowRect(IntPtr w,out RECT r);
    [DllImport("user32.dll")] static extern bool SetCursorPos(int x,int y);
    [DllImport("user32.dll")] static extern void mouse_event(uint flags,uint x,uint y,uint data,UIntPtr extra);
    public static bool MouseClick(int x,int y){if(!SetCursorPos(x,y))return false;mouse_event(2,0,0,0,UIntPtr.Zero);mouse_event(4,0,0,0,UIntPtr.Zero);return true;}
    [StructLayout(LayoutKind.Sequential)] public struct RECT {public int Left,Top,Right,Bottom;}
    public static int[] Bounds(IntPtr w){RECT r;if(!GetWindowRect(w,out r))throw new InvalidOperationException("GetWindowRect failed");return new int[]{r.Left,r.Top,r.Right,r.Bottom};}
    public static string Class(IntPtr w){var b=new StringBuilder(256);GetClassName(w,b,b.Capacity);return b.ToString();}
    public static string Title(IntPtr w){var b=new StringBuilder(4096);GetWindowText(w,b,b.Capacity);return b.ToString();}
    public static string Text(IntPtr w){var b=new StringBuilder(32768);IntPtr r;TextMsg(w,0xD,(IntPtr)b.Capacity,b,2,1500,out r);return b.ToString();}
    public static bool SetText(IntPtr w,string value){IntPtr r;return SetMsg(w,0xC,IntPtr.Zero,value,2,3000,out r)!=IntPtr.Zero&&r!=IntPtr.Zero;}
    public static IntPtr[] Windows(int pid){var a=new List<IntPtr>();EnumWindows((w,p)=>{uint id;GetWindowThreadProcessId(w,out id);if(id==pid&&IsWindowVisible(w))a.Add(w);return true;},IntPtr.Zero);return a.ToArray();}
    public static IntPtr[] Children(IntPtr w){var a=new List<IntPtr>();EnumChildWindows(w,(h,p)=>{if(IsWindowVisible(h))a.Add(h);return true;},IntPtr.Zero);return a.ToArray();}
    public static bool Click(IntPtr w){if(!IsWindow(w)||!IsWindowEnabled(w))return false;return PostMessage(w,0xF5,IntPtr.Zero,IntPtr.Zero);}
    // TreeView messages with pointer parameters are not marshalled across
    // processes. Read its actual Unicode labels using memory in the target.
    [DllImport("kernel32.dll",SetLastError=true)] static extern IntPtr OpenProcess(uint access,bool inherit,uint pid);
    [DllImport("kernel32.dll",SetLastError=true)] static extern IntPtr VirtualAllocEx(IntPtr p,IntPtr address,UIntPtr size,uint type,uint protect);
    [DllImport("kernel32.dll",SetLastError=true)] static extern bool VirtualFreeEx(IntPtr p,IntPtr address,UIntPtr size,uint type);
    [DllImport("kernel32.dll",SetLastError=true)] static extern bool WriteProcessMemory(IntPtr p,IntPtr address,byte[] data,UIntPtr size,out UIntPtr written);
    [DllImport("kernel32.dll",SetLastError=true)] static extern bool ReadProcessMemory(IntPtr p,IntPtr address,byte[] data,UIntPtr size,out UIntPtr read);
    [DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr h);
    [DllImport("user32.dll",EntryPoint="SendMessageW")] static extern IntPtr Send(IntPtr h,uint m,IntPtr wp,IntPtr lp);
    [StructLayout(LayoutKind.Sequential)]
    struct TVITEM {public uint mask;public IntPtr item;public uint state,stateMask;public IntPtr text;public int textMax,image,selectedImage,children;public IntPtr param;}
    public static bool TreeAtTop(IntPtr tree){return Send(tree,0x110A,(IntPtr)5,IntPtr.Zero)==Send(tree,0x110A,IntPtr.Zero,IntPtr.Zero);}
    public static int TreeState(IntPtr tree,bool child=false){
        IntPtr item=Send(tree,0x110A,IntPtr.Zero,IntPtr.Zero);
        if(child)item=Send(tree,0x110A,(IntPtr)4,item);
        if(item==IntPtr.Zero)throw new InvalidOperationException("Missing tree item");
        return (int)((Send(tree,0x1127,item,(IntPtr)0xF000).ToInt64()>>12)&15);
    }
    [DllImport("user32.dll")] static extern bool ClientToScreen(IntPtr w,ref POINT pt);
    [StructLayout(LayoutKind.Sequential)] struct POINT {public int x,y;}
    public static int[] TreeCheckboxBounds(IntPtr tree){
        uint pid;GetWindowThreadProcessId(tree,out pid);
        IntPtr process=OpenProcess(0x0038,false,pid),remote=IntPtr.Zero;
        if(process==IntPtr.Zero)throw new InvalidOperationException("OpenProcess failed");
        try{
            remote=VirtualAllocEx(process,IntPtr.Zero,(UIntPtr)64,0x3000,4);
            if(remote==IntPtr.Zero)throw new InvalidOperationException("VirtualAllocEx failed");
            IntPtr item=Send(tree,0x110A,IntPtr.Zero,IntPtr.Zero);
            byte[] b=new byte[64];Array.Copy(BitConverter.GetBytes(item.ToInt64()),b,8);UIntPtr n;
            if(!WriteProcessMemory(process,remote,b,(UIntPtr)b.Length,out n)||Send(tree,0x1104,(IntPtr)1,remote)==IntPtr.Zero||!ReadProcessMemory(process,remote,b,(UIntPtr)b.Length,out n))throw new InvalidOperationException("TVM_GETITEMRECT failed");
            int left=BitConverter.ToInt32(b,0),top=BitConverter.ToInt32(b,4),bottom=BitConverter.ToInt32(b,12),y=(top+bottom)/2;
            int first=-1,last=-1;
            for(int x=Math.Max(0,left-64);x<left;x++){
                Array.Clear(b,0,b.Length);Array.Copy(BitConverter.GetBytes(x),0,b,0,4);Array.Copy(BitConverter.GetBytes(y),0,b,4,4);
                if(!WriteProcessMemory(process,remote,b,(UIntPtr)b.Length,out n))throw new InvalidOperationException("write hit test failed");
                Send(tree,0x1111,IntPtr.Zero,remote);
                if(!ReadProcessMemory(process,remote,b,(UIntPtr)b.Length,out n))throw new InvalidOperationException("read hit test failed");
                if((BitConverter.ToInt32(b,8)&0x40)!=0){if(first<0)first=x;last=x;}
            }
            if(first<0||last<first)throw new InvalidOperationException("No checkbox hit area");
            var origin=new POINT{x=first,y=top};ClientToScreen(tree,ref origin);
            return new int[]{origin.x,origin.y,last-first+1,bottom-top};
        }finally{if(remote!=IntPtr.Zero)VirtualFreeEx(process,remote,UIntPtr.Zero,0x8000);CloseHandle(process);}
    }
    public static string[] TreeNames(IntPtr tree){
        uint pid;GetWindowThreadProcessId(tree,out pid);
        IntPtr process=OpenProcess(0x0038,false,pid);
        if(process==IntPtr.Zero)throw new InvalidOperationException("OpenProcess for TreeView failed");
        IntPtr remote=IntPtr.Zero,local=IntPtr.Zero;
        try {
            int sz=Marshal.SizeOf(typeof(TVITEM));int capacity=32768;
            remote=VirtualAllocEx(process,IntPtr.Zero,(UIntPtr)(sz+capacity*2),0x3000,4);
            if(remote==IntPtr.Zero)throw new InvalidOperationException("VirtualAllocEx for TreeView failed");
            local=Marshal.AllocHGlobal(sz);var names=new List<string>();
            var queue=new Queue<IntPtr>();IntPtr first=Send(tree,0x110A,IntPtr.Zero,IntPtr.Zero);
            if(first!=IntPtr.Zero)queue.Enqueue(first);
            while(queue.Count>0){
                IntPtr item=queue.Dequeue();
                var next=Send(tree,0x110A,(IntPtr)1,item);if(next!=IntPtr.Zero)queue.Enqueue(next);
                var child=Send(tree,0x110A,(IntPtr)4,item);if(child!=IntPtr.Zero)queue.Enqueue(child);
                var tv=new TVITEM{mask=1,item=item,text=IntPtr.Add(remote,sz),textMax=capacity};
                Marshal.StructureToPtr(tv,local,false);var b=new byte[sz];Marshal.Copy(local,b,0,sz);UIntPtr n;
                if(!WriteProcessMemory(process,remote,b,(UIntPtr)sz,out n)||n.ToUInt64()!=(ulong)sz)throw new InvalidOperationException("write TVITEM failed");
                if(Send(tree,0x113E,IntPtr.Zero,remote)==IntPtr.Zero)throw new InvalidOperationException("TVM_GETITEMW failed");
                byte[] txt=new byte[capacity*2];
                if(!ReadProcessMemory(process,IntPtr.Add(remote,sz),txt,(UIntPtr)txt.Length,out n))throw new InvalidOperationException("read TreeView text failed");
                string name=Encoding.Unicode.GetString(txt);int zero=name.IndexOf('\0');names.Add(zero<0?name:name.Substring(0,zero));
                if(names.Count>100000)throw new InvalidOperationException("unexpected TreeView size");
            }
            return names.ToArray();
        }finally{if(local!=IntPtr.Zero)Marshal.FreeHGlobal(local);if(remote!=IntPtr.Zero)VirtualFreeEx(process,remote,UIntPtr.Zero,0x8000);CloseHandle(process);}
    }
    public static bool Close(IntPtr w){return PostMessage(w,0x10,IntPtr.Zero,IntPtr.Zero);}
}
'@
$shots=[Collections.Generic.List[object]]::new()
$results=[Collections.Generic.List[object]]::new()
$processes=[Collections.Generic.List[Diagnostics.Process]]::new()
function Log([string]$s){$line="[$(Get-Date -Format HH:mm:ss.fff)] $s";Write-Host $line;Add-Content -LiteralPath "$Output\gui.log" -Value $line -Encoding utf8}
function Check([bool]$v,[string]$what){if(!$v){throw "ASSERTION FAILED: $what"};Log "PASS: $what"}
function Put($p,$s){[IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($p))|Out-Null;[IO.File]::WriteAllText($p,$s)}
function Launch([string[]]$argsList){
    $q=@();foreach($arg in $argsList){$q+=('"'+$arg.Replace('"','\"')+'"')}
    $p=Start-Process -FilePath $Exe -ArgumentList $q -PassThru
    $processes.Add($p);return $p
}
function UiElements([IntPtr]$h){
    try{
        $rootElement=[System.Windows.Automation.AutomationElement]::FromHandle($h)
        if($null -eq $rootElement){return}
        $elements=$rootElement.FindAll([System.Windows.Automation.TreeScope]::Descendants,[System.Windows.Automation.Condition]::TrueCondition)
        foreach($element in $elements){$element}
    }catch{}
}
function UiFind([IntPtr]$h,[string]$name,[string]$kind=''){
    $until=(Get-Date).AddSeconds(5)
    do{
        foreach($e in (UiElements $h)){
            try{
                if($e.Current.Name -eq $name -and (!$kind -or $e.Current.ControlType.ProgrammaticName -eq "ControlType.$kind")){return $e}
            }catch{}
        }
        Start-Sleep -Milliseconds 80
    }while((Get-Date) -lt $until)
    throw "UI Automation control not found: $name / $kind"
}
function UiPhysicalClick([IntPtr]$h,$element,[bool]$left=$false){
    [GUI]::SetForegroundWindow($h)|Out-Null
    Start-Sleep -Milliseconds 140
    $r=$element.Current.BoundingRectangle
    if($r.IsEmpty -or $r.Width -lt 1 -or $r.Height -lt 1){throw "No on-screen bounds for $($element.Current.Name)"}
    $x=if($left){$r.Left+[Math]::Min(10,$r.Width/2)}else{$r.Left+$r.Width/2}
    $y=$r.Top+$r.Height/2
    Check ([GUI]::MouseClick([int]$x,[int]$y)) "desktop click $($element.Current.Name) at $([int]$x),$([int]$y)"
    Start-Sleep -Milliseconds 250
}
function UiClick([IntPtr]$h,[string]$name){
    # TaskDialog exposes its command links as Pane, not Button.
    $e=UiFind $h $name
    UiPhysicalClick $h $e
}
function UiCheck([IntPtr]$h,[string]$name){
    $e=UiFind $h $name 'CheckBox'
    $pattern=$e.GetCurrentPattern([System.Windows.Automation.TogglePattern]::Pattern)
    if($pattern.Current.ToggleState -ne [System.Windows.Automation.ToggleState]::On){UiPhysicalClick $h $e $true}
    $until=(Get-Date).AddSeconds(3)
    do{
        $e=UiFind $h $name 'CheckBox'
        $pattern=$e.GetCurrentPattern([System.Windows.Automation.TogglePattern]::Pattern)
        if($pattern.Current.ToggleState -eq [System.Windows.Automation.ToggleState]::On){Log "PASS: checked $name";return}
        Start-Sleep -Milliseconds 80
    }while((Get-Date) -lt $until)
    throw "Checkbox did not enter checked state: $name"
}
function DumpUi([IntPtr]$h){
    foreach($e in (UiElements $h)){
        try{Log ("UIA: "+$e.Current.ControlType.ProgrammaticName+" id="+$e.Current.AutomationId+" name="+$e.Current.Name)}catch{}
    }
}
function Window([Diagnostics.Process]$p,[string]$title,[string]$child='', [int]$timeout=15000){
    $until=(Get-Date).AddMilliseconds($timeout)
    do{
        if($p.HasExited){throw "Process exited $($p.ExitCode) before window $title / $child"}
        foreach($h in [GUI]::Windows($p.Id)){
            if([GUI]::Title($h) -ne $title){continue}
            if(!$child){return $h}
            foreach($c in [GUI]::Children($h)){if([GUI]::Text($c).Contains($child)){return $h}}
            foreach($e in (UiElements $h)){try{if($e.Current.Name.Contains($child)){return $h}}catch{}}
        }
        Start-Sleep -Milliseconds 80
    }while((Get-Date) -lt $until)
    foreach($h in [GUI]::Windows($p.Id)){Log ('Window: '+[GUI]::Title($h));DumpUi $h}
    throw "Window not found: $title / $child"
}
function FindChild([IntPtr]$h,[string]$text){
    foreach($c in [GUI]::Children($h)){if([GUI]::Text($c).Contains($text)){return $c}}
    throw "Control not found: $text"
}
function Id([IntPtr]$h,[int]$id){$c=[GUI]::GetDlgItem($h,$id);if($c -eq [IntPtr]::Zero){throw "Control ID $id not found"};return $c}
function Click([IntPtr]$h,[IntPtr]$c){
    [GUI]::SetForegroundWindow($h)|Out-Null
    Check ([GUI]::Click($c)) "invoke $([GUI]::GetDlgCtrlID($c))"
    Start-Sleep -Milliseconds 180
}
function EndProcess([Diagnostics.Process]$p,[int]$code=0){
    Check ($p.WaitForExit(30000)) 'process exits'
    Check ($p.ExitCode -eq $code) "exit code $code"
}
function Capture([string]$name,[IntPtr]$h=[IntPtr]::Zero){
    if($h -ne [IntPtr]::Zero){[GUI]::SetForegroundWindow($h)|Out-Null;Start-Sleep -Milliseconds 300}
    if($h -ne [IntPtr]::Zero){
        $r=[GUI]::Bounds($h);$screen=[Windows.Forms.Screen]::FromHandle($h).Bounds
        $dx=([double]$r[0]+$r[2]-2*$screen.Left-$screen.Width)/2
        $dy=([double]$r[1]+$r[3]-2*$screen.Top-$screen.Height)/2
        Log "CENTER: $name dx=$dx dy=$dy"
        Check ([Math]::Abs($dx) -le 10 -and [Math]::Abs($dy) -le 10) "centered within 10 px: $name"
    }
    $bounds=[Windows.Forms.SystemInformation]::VirtualScreen
    if($bounds.Width -lt 100 -or $bounds.Height -lt 100){throw "No usable virtual screen: $bounds"}
    $bmp=[Drawing.Bitmap]::new($bounds.Width,$bounds.Height)
    $graphics=[Drawing.Graphics]::FromImage($bmp)
    try{
        $graphics.CopyFromScreen($bounds.Left,$bounds.Top,0,0,$bmp.Size,[Drawing.CopyPixelOperation]::SourceCopy)
        $file="$Output\$name.png";$bmp.Save($file,[Drawing.Imaging.ImageFormat]::Png)
        $colors=[Collections.Generic.HashSet[int]]::new()
        for($y=0;$y -lt $bmp.Height;$y+=20){for($x=0;$x -lt $bmp.Width;$x+=20){[void]$colors.Add($bmp.GetPixel($x,$y).ToArgb())}}
        $titles=@(Get-Process|Where-Object {$_.MainWindowTitle}|ForEach-Object {$_.MainWindowTitle})
        $shots.Add([ordered]@{file="$name.png";width=$bounds.Width;height=$bounds.Height;x=$bounds.Left;y=$bounds.Top;sampleColors=$colors.Count;window=if($h -ne [IntPtr]::Zero){[GUI]::Title($h)}else{''};windowBounds=if($h -ne [IntPtr]::Zero){try{$r=[System.Windows.Automation.AutomationElement]::FromHandle($h).Current.BoundingRectangle;@{x=$r.X;y=$r.Y;width=$r.Width;height=$r.Height}}catch{$null}}else{$null};titles=$titles;sha256=(Get-FileHash $file -Algorithm SHA256).Hash})
        Log "FULL DESKTOP: $name.png $($bounds.Width)x$($bounds.Height), colors=$($colors.Count)"
        if($colors.Count -lt 3){throw 'Desktop capture is blank or uniform'}
    }finally{$graphics.Dispose();$bmp.Dispose()}
}
function Case([string]$name,[scriptblock]$body){
    Log "TEST: $name"
    $before=$processes.Count
    try{& $body;$results.Add([ordered]@{name=$name;status='PASS'})}
    catch{
        $detail=$_.Exception.Message;Log "FAIL: $name : $detail"
        $results.Add([ordered]@{name=$name;status='FAIL';detail=$detail})
        try{foreach($pr in $processes){if(!$pr.HasExited){foreach($wh in [GUI]::Windows($pr.Id)){DumpUi $wh}}};Capture ('failure-'+($results.Count.ToString('00')))}catch{Log "Failure capture: $_"}
    }finally{
        for($i=$before;$i -lt $processes.Count;$i++){if(!$processes[$i].HasExited){Stop-Process -Id $processes[$i].Id -Force -ErrorAction SilentlyContinue}}
    }
}
try{
    Remove-Item -LiteralPath "HKCU:\Software\IQ Online Studio\PackOut" -Recurse -Force -ErrorAction SilentlyContinue
    Log "Runner OS: $([Environment]::OSVersion.VersionString); interactive=$([Environment]::UserInteractive); session=$((Get-Process -Id $PID).SessionId)"
    Case 'Full virtual desktop baseline' {Capture '00-desktop'}
    Case 'File conflict: command links, apply all, rename' {
        $a=Join-Path $root 'file\A'
        Put "$a\Music.flac" 'new';Put "$root\file\Music.flac" 'old'
        Put "$a\Track.flac" 'new2';Put "$root\file\Track.flac" 'old2'
        $p=Launch @('--copy',$a)
        $h=Window $p '替换或跳过文件' '保留这两个文件'
        Capture '01-file-conflict' $h
        DumpUi $h
        UiCheck $h '对所有当前项目执行此操作'
        Capture '02-file-conflict-apply-all' $h
        UiClick $h '保留这两个文件 (重命名)'
        EndProcess $p
        Check (([IO.File]::ReadAllText("$root\file\Music (1).flac")) -eq 'new') 'first conflict renamed'
        Check (([IO.File]::ReadAllText("$root\file\Track (1).flac")) -eq 'new2') 'second conflict used apply-all'
        Check ([IO.File]::Exists("$a\Music.flac")) 'copy retains source'
    }
    Case 'Folder conflict: merge and retain hierarchy' {
        $a=Join-Path $root 'folder\A'
        Put "$a\Music\one.txt" 'one';Put "$root\folder\Music\two.txt" 'two'
        $p=Launch @('--autodel',$a)
        $h=Window $p '确认文件夹替换' '合并文件夹'
        Capture '03-folder-conflict' $h
        UiClick $h '合并文件夹';EndProcess $p
        Check ([IO.File]::Exists("$root\folder\Music\one.txt")) 'merged source file'
        Check ([IO.File]::Exists("$root\folder\Music\two.txt")) 'existing destination kept'
        Check (!(Test-Path -LiteralPath $a)) 'AutoDel removed empty source'
    }
    Case 'TakeOut merge: naming, dedup and path separator live preview' {
        $a=Join-Path $root 'take\A';$b=Join-Path $root 'take\B'
        Put "$a\Music\Album\01.flac" 'same';Put "$b\duplicate.flac" 'same'
        Put "$b\Pictures\tag\01.png" 'distinct'
        $p=Launch @('--batch-takeout',$a,$b)
        $h=Window $p 'PackOut - TakeOut' '将所有文件夹合并Take'
        Capture '04-takeout-multi' $h
        UiClick $h '将所有文件夹合并Take'
        $h=Window $p 'PackOut - TakeOut' '原文件名，有同名文件时重命名'
        Capture '05-takeout-naming' $h
        DumpUi $h
        UiCheck $h '若文件完全相同，仅保留第一个，其他跳过'
        UiClick $h '相对路径/文件名'
        $h=Window $p '重命名' '设置路径分隔符'
        Check (([GUI]::GetDlgItem($h,2)) -eq [IntPtr]::Zero) 'separator settings has no Cancel button'
        [void](FindChild $h 'Music/Album/01.flac → Music_Album_01.flac')
        [void](FindChild $h 'Pictures/tag/01.png → Pictures_tag_01.png')
        Capture '06-separator-default' $h
        Check ([GUI]::SetText((Id $h 10),'-')) 'edit separator'
        Start-Sleep -Milliseconds 100
        [void](FindChild $h 'Music-Album-01.flac')
        Capture '07-separator-live-preview' $h
        Click $h (Id $h 1);EndProcess $p
        $out="$root\take\A and 1 folders (TakeOut)"
        Check ([IO.File]::Exists("$out\A-Music-Album-01.flac")) 'separator applied'
        Check (![IO.File]::Exists("$out\B-duplicate.flac")) 'checked dedup applied'
        Check ([IO.File]::Exists("$out\B-Pictures-tag-01.png")) 'distinct file kept'
    }
    Case 'TakeOut rename template: back, invalid template, preview and confirmation' {
        $a=Join-Path $root 'pattern\A'
        Put "$a\Music.flac" 'first';Put "$a\Music\Music.flac" 'second'
        $p=Launch @('--takeout',$a)
        $h=Window $p 'PackOut - TakeOut' '原文件名，有同名文件时重命名'
        UiClick $h '原文件名，有较深层同名文件时重命名到“相对路径/文件名”'
        $h=Window $p '重命名' '设置路径分隔符'
        Click $h (Id $h 11)
        $h=Window $p 'PackOut - TakeOut' '原文件名，有同名文件时重命名'
        UiClick $h '原文件名，有同名文件时重命名'
        $h=Window $p '重命名' '设置重命名内容'
        Check (([GUI]::GetDlgItem($h,2)) -eq [IntPtr]::Zero) 'rename settings has no Cancel button'
        [void](FindChild $h ("%index%`t1 2 34 567"))
        Capture '08-rename-default' $h
        Check ([GUI]::SetText((Id $h 10),'%filename%')) 'invalid template entered'
        Start-Sleep -Milliseconds 100
        Check (![GUI]::IsWindowEnabled((Id $h 1))) 'invalid template disables OK'
        Check ([GUI]::SetText((Id $h 10),'%filename% (%index000%)')) 'padded index template entered'
        Start-Sleep -Milliseconds 100
        [void](FindChild $h 'Music (034).flac')
        Check ([GUI]::IsWindowEnabled((Id $h 1))) 'valid template enables OK'
        Capture '09-rename-live-preview' $h
        Click $h (Id $h 1);EndProcess $p
        Check ([IO.File]::Exists("$root\pattern\A (TakeOut)\Music (001).flac")) 'template applied'
    }
    Case 'Progress: real byte copying, no cancel button, close and report' {
        $a=Join-Path $root 'progress\A'
        [IO.Directory]::CreateDirectory($a)|Out-Null
        for($i=0;$i -lt 16;$i++){
            $f=[IO.File]::Open("$a\large$i.bin",[IO.FileMode]::CreateNew)
            try{$f.SetLength(128MB)}finally{$f.Dispose()}
        }
        $p=Launch @('--batch-copy',$a)
        $h=Window $p 'PackOut' 'MODE=Copy'
        Check (([GUI]::GetDlgItem($h,2)) -eq [IntPtr]::Zero) 'no Cancel button'
        $until=(Get-Date).AddSeconds(8)
        $found=$false
        do{
            if($p.HasExited){break}
            foreach($c in [GUI]::Children($h)){if([GUI]::Text($c) -match '已完成 [0-9.]+%'){$found=$true;break}}
            if(!$found){Start-Sleep -Milliseconds 20}
        }while(!$found -and (Get-Date) -lt $until)
        Check $found 'determinate byte progress'
        Capture '10-byte-progress' $h
        Check ([GUI]::Close($h)) 'close progress via titlebar'
        $h=Window $p 'PackOut' '详细信息'
        Capture '11-cancel-report' $h
        Click $h (Id $h 8)
        EndProcess $p 2
        Check (@(Get-ChildItem -LiteralPath $a -File -Force).Count -eq 16) 'all originals retained'
        Check (@(Get-ChildItem -LiteralPath "$root\progress" -Recurse -Force -Filter '.PackOut-*.tmp').Count -eq 0) 'no unfinished temporary files'
    }
    Case 'Final report: failure, warning, clipboard' {
        $a=Join-Path $root 'report\A'
        Put "$a\good.txt" 'good';Put "$a\locked.txt" 'locked'
        $rel=('a'*130)+'\'+('b'*130)+'\Music.flac';Put "$a\$rel" 'long'
        $lock=[IO.File]::Open("$a\locked.txt",[IO.FileMode]::Open,[IO.FileAccess]::ReadWrite,[IO.FileShare]::None)
        try{
            $p=Launch @('--takeout','--name=path',$a)
            $h=Window $p 'PackOut' '详细信息'
            [void](FindChild $h 'FAILED=1');[void](FindChild $h 'WARNING=1')
            Capture '12-final-report' $h
            Click $h (Id $h 201)
            $clip=Get-Clipboard -Raw
            Check ($clip -match 'FAILED=1' -and $clip -match 'WARNING=1') 'clipboard report content'
            Click $h (Id $h 8);EndProcess $p 1
            Check ([IO.File]::Exists("$a\locked.txt")) 'locked source preserved'
            Check ([IO.File]::Exists("$root\report\A (TakeOut)\good.txt")) 'unrelated file copied'
        }finally{$lock.Dispose()}
    }
    Case 'Close TakeOut command-link window without Cancel button' {
        $a=Join-Path $root 'close\A';Put "$a\one.txt" 'one'
        $p=Launch @('--takeout',$a)
        $h=Window $p 'PackOut - TakeOut' '原文件名，有同名文件时重命名'
        Check (@(UiElements $h | Where-Object { $_.Current.ControlType.ProgrammaticName -eq 'ControlType.Button' -and $_.Current.Name -in @('取消','Cancel') }).Count -eq 0) 'no Cancel button in command-link dialog'
        Check ([GUI]::Close($h)) 'close naming via titlebar'
        EndProcess $p 2
        Check (!(Test-Path -LiteralPath "$root\close\A (TakeOut)")) 'no output created'
    }
    Case 'Close editable TakeOut settings via titlebar' {
        foreach($kind in @('原文件名，有同名文件时重命名','相对路径/文件名')){
            $a=Join-Path $root ('close-settings\A'+[guid]::NewGuid().ToString('N'));Put "$a\one.txt" 'one'
            $p=Launch @('--takeout',$a)
            $h=Window $p 'PackOut - TakeOut' '原文件名，有同名文件时重命名'
            UiClick $h $kind
            $h=Window $p '重命名'
            Check (([GUI]::GetDlgItem($h,2)) -eq [IntPtr]::Zero) 'no Cancel button in editable dialog'
            Check ([GUI]::Close($h)) 'close editable dialog via titlebar'
            EndProcess $p 2
            Check (!(Test-Path -LiteralPath ($a+' (TakeOut)'))) 'cancel does not create output'
        }
    }
    Case 'PackIn: two-level history, selective undo, failure and retry' {
        $log=Join-Path $env:LOCALAPPDATA 'PackOut\history.log'
        $backup=Join-Path $root 'previous-history.log'
        $p=$null;$move=$null
        if(Test-Path -LiteralPath $log){Move-Item -LiteralPath $log -Destination $backup}
        try{
            $a=Join-Path $root 'packin\Music';$b=Join-Path $root 'packin\Videos'
            Put "$a\01.flac" 'new audio';Put "$a\Album\02.flac" 'nested audio'
            Put "$root\packin\01.flac" 'old audio'
            Put "$b\video.mp4" 'original video'
            Put "$root\packin\Music (PackIn)\keep.txt" 'existing folder'
            $move=Launch @('--batch-autodel','--conflict=rename','--folder-conflict=merge',$a,$b)
            EndProcess $move
            Check (Test-Path -LiteralPath $log) 'AutoDel creates history.log'
            Check ((Get-Content -LiteralPath $log -Raw) -match '(?m)^B "([0-9]{13})-') 'Unix millisecond timestamp'
            Check ([IO.File]::Exists("$root\packin\01 (1).flac")) 'history tracks renamed target'
            $p=Launch @('--undo')
            $h=Window $p 'PackOut - PackIn' '历史记录'
            $tree=Id $h 301
            function TreeKey([IntPtr]$tree,[int]$key){
                Check ([GUI]::PostMessage($tree,0x100,[IntPtr]$key,[IntPtr]::Zero)) "tree key $key"
                [void][GUI]::PostMessage($tree,0x101,[IntPtr]$key,[IntPtr]::Zero)
                Start-Sleep -Milliseconds 180
            }
            Check (![GUI]::IsWindowEnabled((Id $h 303))) 'nothing checked by default'
            function CheckboxPixels([IntPtr]$tree,[string]$name){
                $r=[GUI]::TreeCheckboxBounds($tree)
                $bmp=[Drawing.Bitmap]::new($r[2],$r[3]);$g=[Drawing.Graphics]::FromImage($bmp)
                try{
                    $g.CopyFromScreen($r[0],$r[1],0,0,$bmp.Size)
                    $light=0;$dark=0;$all=0
                    for($y=0;$y -lt $bmp.Height;$y++){for($x=0;$x -lt $bmp.Width;$x++){$c=$bmp.GetPixel($x,$y);$all++;if($c.R -gt 180 -and $c.G -gt 180 -and $c.B -gt 180){$light++};if($c.R -lt 50 -and $c.G -lt 50 -and $c.B -lt 50){$dark++}}}
                    $bmp.Save("$Output\checkbox-$name.png",[Drawing.Imaging.ImageFormat]::Png)
                    Log "CHECKBOX $name : $($r[2])x$($r[3]) light=$light dark=$dark total=$all"
                    Check ($light -gt 0 -and $dark -lt ($all*0.65)) "checkbox $name is not a solid black block"
                }finally{$g.Dispose();$bmp.Dispose()}
            }
            Check ([GUI]::TreeState($tree) -eq 1) 'native unchecked index'
            Capture '14-packin-collapsed' $h
            CheckboxPixels $tree 'unchecked'
            $rect=[GUI]::TreeCheckboxBounds($tree)
            Check ([GUI]::MouseClick(($rect[0]+[int]($rect[2]/2)),($rect[1]+[int]($rect[3]/2)))) 'click native parent checkbox'
            Start-Sleep -Milliseconds 200
            Check ([GUI]::TreeState($tree) -eq 2) 'native checked index'
            [void](FindChild $h '已选择 2 个文件夹，共 3 个待恢复文件')
            Capture '14b-packin-checked' $h
            CheckboxPixels $tree 'checked'
            Check ([GUI]::MouseClick(($rect[0]+[int]($rect[2]/2)),($rect[1]+[int]($rect[3]/2)))) 'uncheck native parent checkbox'
            Start-Sleep -Milliseconds 200
            Check ([GUI]::TreeState($tree) -eq 1) 'native checkbox clears'

            TreeKey $tree 39
            TreeKey $tree 40
            TreeKey $tree 32
            [void](FindChild $h '已选择 1 个文件夹，共 2 个待恢复文件')
            Check ([GUI]::TreeState($tree) -eq 3) 'native partial index'
            Check ([GUI]::TreeState($tree,$true) -eq 2) 'native checked child'
            Capture '15-packin-partial-selection' $h
            CheckboxPixels $tree 'partial'
            Click $h (Id $h 302)
            $detail=Window $p 'PackOut - PackIn 详细信息'
            [void](FindChild $detail '01 (1).flac')
            [void](FindChild $detail '原目录结构')
            [void](FindChild $detail 'RESULT目录结构')
            [void](FindChild $detail 'Log')
            Check ([GUI]::Class((Id $detail 104)) -eq 'SysTreeView32') 'original directory tree'
            Check ([GUI]::Class((Id $detail 105)) -eq 'SysTreeView32') 'RESULT directory tree'
            Capture '16-packin-detail' $detail
            $leftNames=@([GUI]::TreeNames((Id $detail 104)))
            $rightNames=@([GUI]::TreeNames((Id $detail 105)))
            Log ('ORIGINAL TREE: '+($leftNames -join ' | '))
            Log ('RESULT TREE: '+($rightNames -join ' | '))
            Check ($leftNames -contains '01.flac' -and $leftNames -contains '02.flac') 'original file names in source tree'
            Check ($rightNames -contains '01 (1).flac' -and $rightNames -contains '02.flac') 'actual renamed destination in RESULT tree'
            Check ([GUI]::Close($detail)) 'close details'
            $h=Window $p 'PackOut - PackIn' '历史记录'
            Click $h (Id $h 303)
            $confirm=Window $p 'PackOut - PackIn' 'CHECK'
            Capture '17-packin-confirm' $confirm
            UiPhysicalClick $confirm (UiFind $confirm 'CHECK' 'Pane')
            $congrats=Window $p '恭喜' '“Music (PackIn) (1)”与原目录完全一致'
            Capture '17b-packin-equal' $congrats
            UiPhysicalClick $congrats (UiFind $congrats '删除PackOut的文件，并恢复目录名称' 'Pane')
            $h=Window $p 'PackOut - PackIn' '历史记录'
            Check (!(Test-Path -LiteralPath "$root\packin\01 (1).flac")) 'verified original moved file removed only on approval'
            Check (!(Test-Path -LiteralPath "$root\packin\Album")) 'PackOut-created output directory removed after cleanup'
            Check ([IO.File]::Exists("$root\packin\Music\01.flac")) 'restore original name and unique directory'
            Check (([IO.File]::ReadAllText("$root\packin\Music\Album\02.flac")) -eq 'nested audio') 'restore original hierarchy'
            Check (([IO.File]::ReadAllText("$root\packin\01.flac")) -eq 'old audio') 'existing destination untouched'
            Check ([IO.File]::Exists("$root\packin\video.mp4")) 'unchecked root untouched'
            Check (Test-Path -LiteralPath $log) 'partially restored batch retains log'
            Capture '18-packin-partial-complete' $h
            Put "$root\packin\video.mp4" 'changed video'
            $tree=Id $h 301
            TreeKey $tree 32
            [void](FindChild $h '已选择 1 个文件夹，共 1 个待恢复文件')
            Click $h (Id $h 303)
            $confirm=Window $p 'PackOut - PackIn' 'CHECK'
            UiPhysicalClick $confirm (UiFind $confirm 'CHECK' 'Pane')
            $modified=Window $p 'PackOut - PackIn' '文件已修改'
            Capture '19-packin-modified-file-prompt' $modified
            UiPhysicalClick $modified (UiFind $modified '跳过该文件' 'Pane')
            $report=Window $p 'PackOut' '详细信息'
            [void](FindChild $report 'FAILED=1')
            Capture '19-packin-modified-file-report' $report
            Click $report (Id $report 8)
            $h=Window $p 'PackOut - PackIn' '历史记录'
            Check (([IO.File]::ReadAllText("$root\packin\video.mp4")) -eq 'changed video') 'changed file not moved'
            Check (Test-Path -LiteralPath $log) 'failed undo retains log'
            Put "$root\packin\video.mp4" 'original video'
            TreeKey (Id $h 301) 32
            Click $h (Id $h 303)
            $confirm=Window $p 'PackOut - PackIn' 'CHECK'
            UiPhysicalClick $confirm (UiFind $confirm 'CHECK' 'Pane')
            $congrats=Window $p '恭喜' '“Videos (PackIn)”与原目录完全一致'
            UiPhysicalClick $congrats (UiFind $congrats '什么也不做' 'Pane')
            $h=Window $p 'PackOut - PackIn' '历史记录'
            Check (([IO.File]::ReadAllText("$root\packin\Videos (PackIn)\video.mp4")) -eq 'original video') 'retry uses previous restore directory'
            Check (!(Test-Path -LiteralPath "$root\packin\Videos (PackIn) (1)")) 'retry does not create another directory'
            Check (([IO.File]::ReadAllText("$root\packin\video.mp4")) -eq 'original video') 'keep option retains PackOut file'
            Check (!(Test-Path -LiteralPath $log)) 'fully restored batch deletes last history.log'
            Capture '20-packin-empty' $h
            Check ([GUI]::Close($h)) 'close PackIn'
            EndProcess $p
            # A new independent operation verifies the force branch with changed bytes.
            $a=Join-Path $root 'packin-force\Force';Put "$a\force.txt" 'before'
            $move=Launch @('--autodel',$a);EndProcess $move
            Put "$root\packin-force\force.txt" 'after'
            $p=Launch @('--undo')
            $h=Window $p 'PackOut - PackIn' '历史记录'
            TreeKey (Id $h 301) 32
            Click $h (Id $h 303)
            $confirm=Window $p 'PackOut - PackIn' 'CHECK'
            UiPhysicalClick $confirm (UiFind $confirm 'CHECK' 'Pane')
            $modified=Window $p 'PackOut - PackIn' '文件已修改'
            UiPhysicalClick $modified (UiFind $modified '强制继续' 'Pane')
            $h=Window $p 'PackOut - PackIn' '历史记录'
            Check (([IO.File]::ReadAllText("$root\packin-force\Force (PackIn)\force.txt")) -eq 'after') 'force copies current modified bytes'
            Check (([IO.File]::ReadAllText("$root\packin-force\force.txt")) -eq 'after') 'modified source retained without equality approval'
            Check (!(Test-Path -LiteralPath $log)) 'force success deletes completed record'
            Check ([GUI]::Close($h)) 'close forced PackIn'
            EndProcess $p
            $a=Join-Path $root 'packin-nested\A'
            for($i=0;$i -lt 32;$i++){Put "$a\A\Sub\f$i.txt" "value$i"}
            Put "$a\outer.txt" 'outer'
            [void][IO.Directory]::CreateDirectory("$a\A\Empty")
            $move=Launch @('--autodel',$a);EndProcess $move
            $p=Launch @('--undo')
            $h=Window $p 'PackOut - PackIn' '历史记录'
            Click $h (Id $h 302)
            $detail=Window $p 'PackOut - PackIn 详细信息'
            Check ([GUI]::TreeAtTop((Id $detail 104))) 'original tree starts at first root'
            Check ([GUI]::TreeAtTop((Id $detail 105))) 'RESULT tree starts at first root'
            Capture '21-packin-nested-top' $detail
            Check ([GUI]::Close($detail)) 'close nested details'
            $h=Window $p 'PackOut - PackIn' '历史记录'
            TreeKey (Id $h 301) 32
            Click $h (Id $h 303)
            $confirm=Window $p 'PackOut - PackIn' 'CHECK'
            UiPhysicalClick $confirm (UiFind $confirm 'CHECK' 'Pane')
            $congrats=Window $p '恭喜' '“A (PackIn)”与原目录完全一致'
            UiPhysicalClick $congrats (UiFind $congrats '什么也不做' 'Pane')
            $h=Window $p 'PackOut - PackIn' '历史记录'
            Check (Test-Path -LiteralPath "$root\packin-nested\A (PackIn)\A\Empty") 'empty original directory restored'
            Check (([IO.File]::ReadAllText("$root\packin-nested\A (PackIn)\A\Sub\f31.txt")) -eq 'value31') 'same-name PackIn restores original depth'
            Check (([IO.File]::ReadAllText("$root\packin-nested\A (PackIn)\outer.txt")) -eq 'outer') 'same-name PackIn restores outer file'
            Check (!(Test-Path -LiteralPath $log)) 'same-name batch removed after undo'
            Check ([GUI]::Close($h)) 'close nested PackIn'
            EndProcess $p
            $a=Join-Path $root 'packin-recursive\Folder'
            Put "$a\Folder1\Folder2\1.txt" 'one';Put "$a\Folder1\Folder2\Folder3\2.txt" 'two'
            [void][IO.Directory]::CreateDirectory("$a\Folder1\Folder2\Empty")
            $move=Launch @('--autodel','--recursive-target',$a);EndProcess $move
            Check (!(Test-Path -LiteralPath $a)) 'recursive wrapper removed'
            $p=Launch @('--undo')
            $h=Window $p 'PackOut - PackIn' '历史记录'
            TreeKey (Id $h 301) 32
            Click $h (Id $h 303)
            $confirm=Window $p 'PackOut - PackIn' 'CHECK'
            UiPhysicalClick $confirm (UiFind $confirm 'CHECK' 'Pane')
            $congrats=Window $p '恭喜' '“Folder (PackIn)”与原目录完全一致'
            Capture '24-packin-recursive-equal' $congrats
            UiPhysicalClick $congrats (UiFind $congrats '删除PackOut的文件，并恢复目录名称' 'Pane')
            $h=Window $p 'PackOut - PackIn' '历史记录'
            Check (([IO.File]::ReadAllText("$root\packin-recursive\Folder\Folder1\Folder2\Folder3\2.txt")) -eq 'two') 'recursive full original hierarchy restored'
            Check (Test-Path -LiteralPath "$root\packin-recursive\Folder\Folder1\Folder2\Empty") 'recursive empty directory restored'
            Check (!(Test-Path -LiteralPath "$root\packin-recursive\1.txt")) 'recursive approved cleanup deletes output file'
            Check (!(Test-Path -LiteralPath $log)) 'recursive history completed'
            Check ([GUI]::Close($h)) 'close recursive PackIn'
            EndProcess $p
            $a=Join-Path $root 'packin-clear\A';$b=Join-Path $root 'packin-clear\B'
            Put "$a\keep.txt" 'keep';Put "$b\other.txt" 'other'
            $move=Launch @('--batch-autodel',$a,$b);EndProcess $move
            $p=Launch @('--undo')
            $h=Window $p 'PackOut - PackIn' '历史记录'
            Check (![GUI]::IsWindowEnabled((Id $h 304))) 'nothing checked: clear disabled'
            $tree=Id $h 301
            TreeKey $tree 39
            TreeKey $tree 40
            TreeKey $tree 32
            Check ([GUI]::IsWindowEnabled((Id $h 304))) 'selected child enables clear'
            Click $h (Id $h 304)
            $confirm=Window $p 'PackOut - PackIn' '清除历史'
            Capture '22-packin-clear-confirm' $confirm
            Check ([GUI]::Close($confirm)) 'close clear confirmation'
            $h=Window $p 'PackOut - PackIn' '历史记录'
            Check (Test-Path -LiteralPath $log) 'cancel clear retains history'
            Click $h (Id $h 304)
            $confirm=Window $p 'PackOut - PackIn' '清除历史'
            UiPhysicalClick $confirm (UiFind $confirm 'CHECK' 'Pane')
            $h=Window $p 'PackOut - PackIn' '历史记录'
            $remaining=[IO.File]::ReadAllText($log).Replace([string][char]92+[char]92,[string][char]92)
            Check (!$remaining.Contains($a) -and $remaining.Contains($b)) 'clear only checked root in shared operation'
            Check (([IO.File]::ReadAllText("$root\packin-clear\keep.txt")) -eq 'keep') 'clear never touches output file'
            Check (([IO.File]::ReadAllText("$root\packin-clear\other.txt")) -eq 'other') 'unchecked root output remains'
            TreeKey (Id $h 301) 32
            Click $h (Id $h 304)
            $confirm=Window $p 'PackOut - PackIn' '清除历史'
            UiPhysicalClick $confirm (UiFind $confirm 'CHECK' 'Pane')
            $h=Window $p 'PackOut - PackIn' '历史记录'
            Check (!(Test-Path -LiteralPath $log)) 'last selected root deletes history file'
            Check (![GUI]::IsWindowEnabled((Id $h 304))) 'empty history disables clear'
            Capture '23-packin-cleared' $h
            Check ([GUI]::Close($h)) 'close cleared PackIn'
            EndProcess $p

            # One cleanup succeeds, the second fails. After closing PackIn,
            # the durable journal must resume only the second deletion.
            $a=Join-Path $root 'packin-cleanup\Cleanup'
            Put "$a\a.txt" 'alpha';Put "$a\b.txt" 'beta'
            $move=Launch @('--autodel',$a);EndProcess $move
            $p=Launch @('--undo')
            $h=Window $p 'PackOut - PackIn' '历史记录'
            TreeKey (Id $h 301) 32
            Click $h (Id $h 303)
            $confirm=Window $p 'PackOut - PackIn' 'CHECK'
            UiPhysicalClick $confirm (UiFind $confirm 'CHECK' 'Pane')
            $congrats=Window $p '恭喜' '“Cleanup (PackIn)”与原目录完全一致'
            $locked=Join-Path $root 'packin-cleanup\b.txt'
            $lock=[IO.File]::Open($locked,[IO.FileMode]::Open,[IO.FileAccess]::ReadWrite,[IO.FileShare]::None)
            try {
                UiPhysicalClick $congrats (UiFind $congrats '删除PackOut的文件，并恢复目录名称' 'Pane')
                $report=Window $p 'PackOut' '详细信息'
                [void](FindChild $report 'FAILED=1')
                Check ([GUI]::IsWindowEnabled((Id $report 203))) 'manual deletion button shown for retained PackOut files'
                Capture '25-packin-cleanup-failed' $report
                Click $report (Id $report 8)
            }finally{$lock.Dispose()}
            $h=Window $p 'PackOut - PackIn' '历史记录'
            Check (!(Test-Path -LiteralPath "$root\packin-cleanup\a.txt")) 'first output removed'
            Check (Test-Path -LiteralPath $locked) 'failed cleanup source retained'
            Check (Test-Path -LiteralPath $log) 'partial cleanup retains journal'
            Check ([GUI]::Close($h)) 'close pending-cleanup PackIn'
            EndProcess $p
            $p=Launch @('--undo')
            $h=Window $p 'PackOut - PackIn' '历史记录'
            TreeKey (Id $h 301) 32
            Click $h (Id $h 303)
            $confirm=Window $p 'PackOut - PackIn' 'CHECK'
            UiPhysicalClick $confirm (UiFind $confirm 'CHECK' 'Pane')
            $h=Window $p 'PackOut - PackIn' '历史记录'
            Check (!(Test-Path -LiteralPath $locked)) 'cleanup retry removes remaining verified file'
            Check (!(Test-Path -LiteralPath "$root\packin-cleanup\a.txt")) 'cleanup retry does not repeat completed deletion'
            Check (([IO.File]::ReadAllText("$root\packin-cleanup\Cleanup\a.txt")) -eq 'alpha') 'restored first file intact'
            Check (([IO.File]::ReadAllText("$root\packin-cleanup\Cleanup\b.txt")) -eq 'beta') 'restored second file intact'
            Check (!(Test-Path -LiteralPath $log)) 'cleanup retry removes finished history'
            Capture '26-packin-cleanup-retry' $h
            Check ([GUI]::Close($h)) 'close cleanup PackIn'
            EndProcess $p

            # An empty directory tree must also be recoverable from its snapshot.
            $a=Join-Path $root 'packin-empty\\Empty'
            [void](New-Item -ItemType Directory -Path "$a\\Sub\\Leaf" -Force)
            $move=Launch @('--autodel',$a);EndProcess $move
            Check (!(Test-Path -LiteralPath $a)) 'empty-only source removed by AutoDel'
            $p=Launch @('--undo')
            $h=Window $p 'PackOut - PackIn' '历史记录'
            TreeKey (Id $h 301) 32
            Check ([GUI]::IsWindowEnabled((Id $h 303))) 'empty-only history can be selected'
            Click $h (Id $h 303)
            $confirm=Window $p 'PackOut - PackIn' 'CHECK'
            UiPhysicalClick $confirm (UiFind $confirm 'CHECK' 'Pane')
            $congrats=Window $p '恭喜' '“Empty (PackIn)”与原目录完全一致'
            UiPhysicalClick $congrats (UiFind $congrats '什么也不做' 'Pane')
            $h=Window $p 'PackOut - PackIn' '历史记录'
            Check (Test-Path -LiteralPath "$root\\packin-empty\\Empty (PackIn)\\Sub\\Leaf") 'empty-only directories restored'
            Check (!(Test-Path -LiteralPath $log)) 'empty-only history completed'
            Check ([GUI]::Close($h)) 'close empty-only PackIn'
            EndProcess $p

            # A failed-only sibling in a multi-select batch must survive when
            # the successful sibling finishes its PackIn.
            $a=Join-Path $root 'packin-mixed\Success';$b=Join-Path $root 'packin-mixed\Failed'
            Put "$a\ok.txt" 'OK';Put "$b\locked.txt" 'LOCKED'
            $lock=[IO.File]::Open("$b\locked.txt",[IO.FileMode]::Open,[IO.FileAccess]::ReadWrite,[IO.FileShare]::None)
            try{
                $move=Launch @('--batch-autodel',"--report=$Output\packin-mixed-operation.txt",$a,$b)
                EndProcess $move 1
            }finally{$lock.Dispose()}
            $p=Launch @('--undo')
            $h=Window $p 'PackOut - PackIn' '历史记录'
            $tree=Id $h 301
            TreeKey $tree 39
            TreeKey $tree 40
            TreeKey $tree 40
            TreeKey $tree 32
            [void](FindChild $h '已选择 1 个文件夹，共 1 个待恢复文件')
            Click $h (Id $h 303)
            $confirm=Window $p 'PackOut - PackIn' 'CHECK'
            UiPhysicalClick $confirm (UiFind $confirm 'CHECK' 'Pane')
            $congrats=Window $p '恭喜' '“Success (PackIn)”与原目录完全一致'
            UiPhysicalClick $congrats (UiFind $congrats '什么也不做' 'Pane')
            $h=Window $p 'PackOut - PackIn' '历史记录'
            $remaining=[IO.File]::ReadAllText($log).Replace([string][char]92+[char]92,[string][char]92)
            Check ($remaining.Contains($b) -and !$remaining.Contains($a)) 'failed-only sibling history preserved'
            Check (([IO.File]::ReadAllText("$b\locked.txt")) -eq 'LOCKED') 'failed original still present'
            TreeKey (Id $h 301) 32
            Check (![GUI]::IsWindowEnabled((Id $h 303))) 'failed-only root cannot run PackIn'
            Check ([GUI]::IsWindowEnabled((Id $h 304))) 'failed-only root can be cleared'
            Click $h (Id $h 304)
            $confirm=Window $p 'PackOut - PackIn' '清除历史'
            UiPhysicalClick $confirm (UiFind $confirm 'CHECK' 'Pane')
            $h=Window $p 'PackOut - PackIn' '历史记录'
            Check (!(Test-Path -LiteralPath $log)) 'clearing failed-only root ends history'
            Check ([GUI]::Close($h)) 'close mixed PackIn'
            EndProcess $p

            # An idle PackIn window must no longer lock out a new AutoDel.
            $live=Join-Path $root 'packin-live-history\Live'
            Put "$live\new.txt" 'NEW'
            $p=Launch @('--undo')
            $h=Window $p 'PackOut - PackIn' '历史记录'
            $move=Launch @('--autodel',$live)
            EndProcess $move
            Check ([IO.File]::Exists("$root\packin-live-history\new.txt")) 'AutoDel works while PackIn history remains open'
            Check (Test-Path -LiteralPath $log) 'concurrent AutoDel writes history'
            Start-Sleep -Milliseconds 1600
            $historyNodes=@([GUI]::TreeNames((Id $h 301)))
            Check ((@($historyNodes | Where-Object {$_ -match 'Live'})).Count -gt 0) 'PackIn history refreshes automatically after external AutoDel'
            Check ([GUI]::Close($h)) 'close idle PackIn'
            EndProcess $p
            $p=Launch @('--undo')
            $h=Window $p 'PackOut - PackIn' '历史记录'
            TreeKey (Id $h 301) 32
            Click $h (Id $h 304)
            $confirm=Window $p 'PackOut - PackIn' '清除历史'
            UiPhysicalClick $confirm (UiFind $confirm 'CHECK' 'Pane')
            Check (!(Test-Path -LiteralPath $log)) 'live AutoDel history can be cleared'
            Check ([GUI]::Close($h)) 'close live PackIn'
            EndProcess $p

            # Rename conflict must keep both user data and the restored copy.
            $a=Join-Path $root 'packin-rename-conflict\Target'
            Put "$a\data.txt" 'ORIGINAL'
            $move=Launch @('--autodel',$a);EndProcess $move
            Put "$a\blocker.txt" 'USER DATA'
            $p=Launch @('--undo')
            $h=Window $p 'PackOut - PackIn' '历史记录'
            TreeKey (Id $h 301) 32
            Click $h (Id $h 303)
            $confirm=Window $p 'PackOut - PackIn' 'CHECK'
            UiPhysicalClick $confirm (UiFind $confirm 'CHECK' 'Pane')
            $congrats=Window $p '恭喜' '“Target (PackIn)”与原目录完全一致'
            UiPhysicalClick $congrats (UiFind $congrats '删除PackOut的文件，并恢复目录名称' 'Pane')
            $renameError=Window $p '恢复失败' '恢复'
            Capture '27-packin-rename-conflict' $renameError
            UiPhysicalClick $renameError (UiFind $renameError '行' 'Pane')
            $report=Window $p 'PackOut' '详细信息'
            [void](FindChild $report 'FAILED=1')
            Click $report (Id $report 8)
            Check (([IO.File]::ReadAllText("$a\blocker.txt")) -eq 'USER DATA') 'rename conflict never overwrites existing source'
            Check (([IO.File]::ReadAllText("$root\packin-rename-conflict\Target (PackIn)\data.txt")) -eq 'ORIGINAL') 'rename conflict retains recovered copy'
            Check (Test-Path -LiteralPath $log) 'rename failure retains history'
            $h=Window $p 'PackOut - PackIn' '历史记录'
            Check ([GUI]::Close($h)) 'close rename-conflict PackIn'
            EndProcess $p
            Remove-Item -LiteralPath $a -Recurse -Force
            $p=Launch @('--undo')
            $h=Window $p 'PackOut - PackIn' '历史记录'
            TreeKey (Id $h 301) 32
            Click $h (Id $h 303)
            $confirm=Window $p 'PackOut - PackIn' 'CHECK'
            UiPhysicalClick $confirm (UiFind $confirm 'CHECK' 'Pane')
            $h=Window $p 'PackOut - PackIn' '历史记录'
            Check (([IO.File]::ReadAllText("$a\data.txt")) -eq 'ORIGINAL') 'rename retry succeeds without duplicate confirmation'
            Check (!(Test-Path -LiteralPath $log)) 'rename retry clears completed history'
            Check ([GUI]::Close($h)) 'close rename-retry PackIn'
            EndProcess $p

        }finally{
            foreach($proc in @($p,$move)){if($proc -and !$proc.HasExited){Stop-Process -Id $proc.Id -Force;[void]$proc.WaitForExit(3000)}}
            if(Test-Path -LiteralPath $log){Copy-Item -LiteralPath $log -Destination "$Output\packin-test-history.log" -Force;Remove-Item -LiteralPath $log -Force}
            if(Test-Path -LiteralPath $backup){Move-Item -LiteralPath $backup -Destination $log}
        }
    }
    Case 'Error report: inaccessible source' {
        $p=Launch @('--copy',"$root\does-not-exist")
        $h=Window $p 'PackOut' '详细信息'
        Capture '13-invalid-source-report' $h
        [void](FindChild $h 'FAILED=1')
        Click $h (Id $h 8);EndProcess $p 1
    }
}finally{
    $report=[ordered]@{runner=$env:RUNNER_OS;os=[Environment]::OSVersion.VersionString;session=(Get-Process -Id $PID).SessionId;pass=@($results|Where-Object status -eq 'PASS').Count;fail=@($results|Where-Object status -eq 'FAIL').Count;tests=$results;screenshots=$shots}
    $report|ConvertTo-Json -Depth 8|Set-Content "$Output\gui-report.json" -Encoding utf8
    Remove-Item -LiteralPath $root -Recurse -Force -ErrorAction SilentlyContinue
    Log "SUMMARY: PASS=$($report.pass) FAILED=$($report.fail) SCREENSHOTS=$($shots.Count)"
}
if($report.fail){throw 'GUI tests failed; inspect gui-report.json and full-desktop PNGs'}
