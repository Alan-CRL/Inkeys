param(
    [string]$ExePath = '',
    [string]$OutputRoot = '',
    [string]$ManifestPath = '',
    [int]$LaunchTimeoutSeconds = 180,
    [int]$CaptureTimeoutSeconds = 0,
    [int]$HardwareTimeoutSeconds = 15,
    [switch]$Zip,
    [switch]$ResourceProbes,
    [switch]$SkipResourceProbes,
    [switch]$ZhaoxinProbe,
    [string]$HardwareQuery = '',
    [string]$CaptureRoot = ''
)
$ErrorActionPreference = 'Stop'
$scriptDirectory = Split-Path -Parent $MyInvocation.MyCommand.Path
$collectorScriptPath = $MyInvocation.MyCommand.Path
. (Join-Path $scriptDirectory 'Performance.Common.ps1')

function Get-HardwareQuery([string]$Name) {
    $definitions = @{
        computer = @('Win32_ComputerSystem', @('Manufacturer','Model','TotalPhysicalMemory','NumberOfLogicalProcessors'))
        cpu = @('Win32_Processor', @('Name','Manufacturer','Architecture','NumberOfCores','NumberOfLogicalProcessors','MaxClockSpeed','CurrentClockSpeed'))
        os = @('Win32_OperatingSystem', @('Caption','Version','BuildNumber','ServicePackMajorVersion','OSArchitecture','TotalVisibleMemorySize','FreePhysicalMemory'))
        gpu = @('Win32_VideoController', @('Name','PNPDeviceID','DriverVersion','DriverDate','AdapterRAM','CurrentHorizontalResolution','CurrentVerticalResolution','CurrentRefreshRate','Status'))
        monitor = @('Win32_DesktopMonitor', @('Name','ScreenWidth','ScreenHeight','PixelsPerXLogicalInch','PixelsPerYLogicalInch','Status'))
    }
    if ($Name -eq 'power') {
        $powerTool = Join-Path $env:SystemRoot 'System32\powercfg.exe'
        $text = @(& $powerTool /getactivescheme 2>&1)
        if ($LASTEXITCODE -ne 0) { throw "powercfg 退出码 $LASTEXITCODE" }
        return @{query=$Name; status='available'; raw=($text -join [Environment]::NewLine); errors=@()}
    }
    if (-not $definitions.ContainsKey($Name)) { throw '未知硬件查询' }
    $className = $definitions[$Name][0]; $fields = $definitions[$Name][1]
    Add-Type -AssemblyName System.Management
    $searcher = New-Object System.Management.ManagementObjectSearcher(('SELECT ' + ($fields -join ',') + ' FROM ' + $className))
    $values = New-Object Collections.ArrayList
    $errors = New-Object Collections.ArrayList
    try {
        $collection = $searcher.Get()
        try {
            foreach ($item in $collection) {
                $row = @{}
                foreach ($field in $fields) {
                    try {
                        $value = $item[$field]
                        if ($null -eq $value) { [void]$errors.Add(@{field=$field; reason='WMI 返回 null'}); $row[$field]=$null }
                        elseif ($value -is [string] -or $value -is [bool]) { $row[$field]=$value }
                        else { $row[$field]=[string]$value }
                    } catch { $row[$field]=$null; [void]$errors.Add(@{field=$field; reason=$_.Exception.Message}) }
                }
                [void]$values.Add($row); $item.Dispose()
            }
        } finally { $collection.Dispose() }
    } finally { $searcher.Dispose() }
    $status = 'available'
    if ($values.Count -eq 0) { $status='unavailable'; [void]$errors.Add(@{field='*'; reason='WMI 无记录'}) }
    elseif ($errors.Count -gt 0) { $status='partial' }
    return @{query=$Name; status=$status; values=$values; errors=$errors; note='WMI 快照；CPU 当前频率、显存/显示值不能替代实测或软件实际设备/显示配置'}
}

if ($HardwareQuery) {
    try { $value = Get-HardwareQuery $HardwareQuery }
    catch { $value=@{query=$HardwareQuery; status='unavailable'; errors=@(@{field='*'; reason=$_.Exception.Message})} }
    Write-PerfJson (Join-Path $CaptureRoot ('hardware-' + $HardwareQuery + '.json')) $value
    exit 0
}

function Collect-Hardware([string]$Root, [int]$TimeoutSeconds) {
    $queries = New-Object Collections.ArrayList
    $workerExe = Join-Path $PSHOME 'powershell.exe'
    if (-not [IO.File]::Exists($workerExe)) { $workerExe=Join-Path $PSHOME 'pwsh.exe' }
    foreach ($name in @('computer','cpu','os','gpu','monitor','power')) {
        $resultPath = Join-Path $Root ('hardware-' + $name + '.json')
        $worker = $null
        try {
            $arguments = '-NoLogo -NoProfile -ExecutionPolicy Bypass -File "' + $collectorScriptPath + '" -HardwareQuery ' + $name + ' -CaptureRoot "' + $Root + '"'
            $worker = Start-Process -FilePath $workerExe -ArgumentList $arguments -WindowStyle Hidden -PassThru -RedirectStandardOutput (Join-Path $Root ('hardware-' + $name + '.stdout.txt')) -RedirectStandardError (Join-Path $Root ('hardware-' + $name + '.stderr.txt'))
            $workerHandle = $worker.Handle
            if (-not $worker.WaitForExit($TimeoutSeconds * 1000)) {
                # 截止只针对本脚本刚创建、持有句柄的硬件 worker，绝不终止软件实例。
                $worker.Kill(); if (-not $worker.WaitForExit(5000)) { throw '硬件 worker 终止未确认' }
                Write-PerfJson $resultPath @{query=$name; status='timeout'; errors=@(@{field='*'; reason=('硬件 worker 超过 ' + $TimeoutSeconds + ' 秒')})}
            }
            if (-not [IO.File]::Exists($resultPath)) { throw 'worker 未导出结果' }
            [void]$queries.Add((Read-PerfJson $resultPath))
        } catch { [void]$queries.Add(@{query=$name; status='unavailable'; errors=@(@{field='*'; reason=$_.Exception.Message})}) }
        finally {
            if ($worker) {
                try {
                    if (-not $worker.HasExited) { $worker.Kill(); if (-not $worker.WaitForExit(5000)) { throw '硬件 worker 未停止；为避免干扰性能测试，软件尚未启动' } }
                } finally { $worker.Dispose() }
            }
        }
    }
    $dlls=New-Object Collections.ArrayList
    foreach ($name in @('d3d11.dll','dxgi.dll','d2d1.dll','dwrite.dll','dcomp.dll','RTSCom.dll')) {
        $path=Join-Path $env:SystemRoot ('System32\' + $name)
        try { if (-not [IO.File]::Exists($path)) { throw '文件不可用' }; [void]$dlls.Add(@{name=$name; status='available'; file_version=[Diagnostics.FileVersionInfo]::GetVersionInfo($path).FileVersion}) }
        catch { [void]$dlls.Add(@{name=$name; status='unavailable'; reason=$_.Exception.Message}) }
    }
    Write-PerfJson (Join-Path $Root 'hardware.json') @{
        schema_version=1; collected_utc=[DateTime]::UtcNow.ToString('o'); queries=$queries; system_dlls=$dlls;
        collector_ps_version=[string]$PSVersionTable.PSVersion; collector_clr_version=[string][Environment]::Version;
        collector_process_bits=([IntPtr]::Size*8); processor_architecture=$env:PROCESSOR_ARCHITECTURE;
        remote_session_environment=$env:SESSIONNAME; actual_draw3_environment_source='host-NNNN/initialization.json';
        dpi=@{status='see_application_snapshot'; reason='WMI logical DPI 不是软件实际目标 DPI；以软件实际显示初始化证据为准'}
    }
}

function Copy-CurrentLogs([string]$Root, [string]$Executable, $Completion) {
    $budget=16777216L
    $entry=@{name='';status='owner_log_unavailable'}
    try {
        # 只接受 Wait-PerfFinalProcess 校验过的最终进程。按时间窗口补收会混入中转或其他实例。
        if (-not $Completion) { throw '缺少有效的 completion.json，无法确认本轮统一日志' }
        $ownerLog=$Completion['log_file']
        if ($null -eq $ownerLog) { throw '缺少 completion.log_file' }
        if ($ownerLog -isnot [string] -or -not $ownerLog.Trim()) { throw 'completion.log_file 为空或类型无效' }
        $ownerPath=[IO.Path]::GetFullPath($ownerLog)
        $logsDirectory=Join-Path ([IO.Path]::GetDirectoryName($Executable)) 'Inkeys\Logs'
        $name=[IO.Path]::GetFileName($ownerPath)
        if ($ownerPath -ne $ownerLog -or [IO.Path]::GetDirectoryName($ownerPath) -ne $logsDirectory -or
            $name -cnotmatch '^[0-9]{4}-[0-9]{2}-[0-9]{2}T[0-9]{2}-[0-9]{2}-[0-9]{2}(_[0-9]+)?[.]log\z') {
            throw 'completion.log_file 不符合软件统一日志目录或文件名规则'
        }
        $entry['name']=$name
        $info=New-Object IO.FileInfo($ownerPath)
        if (-not $info.Exists) { throw ('统一日志文件缺失或不可访问，'+$name) }
        if ($info.Attributes -band [IO.FileAttributes]::ReparsePoint) { throw '统一日志文件是重解析点，无法确认来源' }
        # 持有只读句柄至复制结束，防止检查后文件被替换或继续增长。
        $source=[IO.File]::OpenRead($ownerPath)
        try {
            $entry['bytes']=$source.Length
            if ($source.Length -eq 0) { throw '统一日志文件为空（0 字节）' }
            if ($source.Length -gt $budget) { throw ('统一日志超过 16 MiB 复制预算，实际 '+$source.Length+' 字节') }
            if ($info.CreationTimeUtc.ToFileTimeUtc() -lt [long]$Completion['process_start_filetime_utc']) { throw '统一日志创建时间早于最终进程' }
            $buffer=New-Object byte[] 4096
            $length=$source.Read($buffer,0,$buffer.Length)
            $head=[Text.Encoding]::UTF8.GetString($buffer,0,$length)
            if ($head -cnotmatch '\A==== Inkeys session start ====\r?\n[^\n]*\n[^\n]*\narch=[^\r\n]* pid=([0-9]+) userId=' -or
                $Matches[1] -cne [string]$Completion['final_pid']) { throw '统一日志会话头缺失或 PID 与最终进程不符' }
            $destination=Join-Path $Root 'ordinary-logs'
            [void][IO.Directory]::CreateDirectory($destination)
            $copyName='00-'+$name
            $target=Join-Path $destination $copyName
            [IO.File]::Copy($ownerPath,$target,$false)
            $copy=New-Object IO.FileInfo($target)
            if ($copy.Length -ne $source.Length) { throw '统一日志副本字节数与原文件不符' }
            $entry['copy_name']=$copyName
            $entry['status']='copied_final_owner'
        } finally { $source.Dispose() }
    } catch {
        $entry['reason']=$_.Exception.Message
        Write-Host ('本轮统一日志未能复制，原因是'+$entry['reason'])
    }
    Write-PerfJson (Join-Path $Root 'ordinary-log-index.json') @{files=@($entry); byte_budget=$budget; note='仅收取最终进程完成握手指定且会话头匹配的统一日志'}
    return ($entry['status'] -eq 'copied_final_owner')
}

$resultRoot=''; $bootstrap=$null; $collectorStatus=$null
try {
    if ($LaunchTimeoutSeconds -lt 1 -or $LaunchTimeoutSeconds -gt 3600 -or $HardwareTimeoutSeconds -lt 1 -or $HardwareTimeoutSeconds -gt 120 -or $CaptureTimeoutSeconds -lt 0) { throw '超时参数无效' }
    if (-not $ExePath) { $ExePath=Join-Path $scriptDirectory 'Inkeys.exe' }
    $ExePath=[IO.Path]::GetFullPath($ExePath)
    if (-not [IO.File]::Exists($ExePath)) { throw '未找到 EXE；请传入路径或将诊断包放在软件旁' }
    if (-not $ManifestPath) { $ManifestPath=Join-Path $scriptDirectory 'diagnostic-manifest.json' }
    $manifest=Read-PerfJson $ManifestPath
    Test-PerfPackageManifest $manifest $ExePath $scriptDirectory
    if ($ZhaoxinProbe -and $manifest['exe_architecture'] -cne 'x64') { throw '-ZhaoxinProbe 仅适用于 x64 诊断包' }
    $runMatrix=$ResourceProbes -and -not $SkipResourceProbes
    $exeHash=$manifest['exe_sha256']
    $names=@('Inkeys','Inkeys64','InkeysArm64',[IO.Path]::GetFileNameWithoutExtension($ExePath))
    foreach ($name in $names) { if ([Diagnostics.Process]::GetProcessesByName($name).Length -gt 0) { throw "已有 $name 进程。请正常退出该实例后再运行诊断包。" } }
    if (-not $OutputRoot) { $OutputRoot=Join-Path $scriptDirectory 'Inkeys-Draw3-Diagnostics' }
    $OutputRoot=[IO.Path]::GetFullPath($OutputRoot)
    [void][IO.Directory]::CreateDirectory($OutputRoot)
    $sessionId='draw3-' + [DateTime]::UtcNow.ToString('yyyyMMdd-HHmmss') + '-' + [Guid]::NewGuid().ToString('N')
    $resultRoot=Join-Path $OutputRoot $sessionId
    if ([IO.Directory]::Exists($resultRoot)) { throw '会话目录已经存在' }
    [void][IO.Directory]::CreateDirectory($resultRoot)
    $startedUtc=[DateTime]::UtcNow
    Write-PerfJson (Join-Path $resultRoot 'collector-session.json') @{schema_version=1; capture_schema=2; package_revision=5; resource_probes_requested=[bool]$ResourceProbes; skip_resource_probes=(-not $runMatrix); zhaoxin_probe=[bool]$ZhaoxinProbe; session_id=$sessionId; started_utc=$startedUtc.ToString('o'); exe_path=$ExePath; exe_sha256=$exeHash; exe_file_version=[Diagnostics.FileVersionInfo]::GetVersionInfo($ExePath).FileVersion; exe_architecture=$manifest['exe_architecture']; argv=@('--draw3-performance',$resultRoot); package_id=$manifest['package_id']; launch_timeout_seconds=$LaunchTimeoutSeconds; capture_timeout_seconds=$CaptureTimeoutSeconds}
    [IO.File]::Copy([IO.Path]::GetFullPath($ManifestPath),(Join-Path $resultRoot 'diagnostic-manifest.json'),$false)
    [IO.File]::WriteAllText((Join-Path $resultRoot 'observations.txt'),"请记录卡顿或图形异常时间、工具、动作、主栏收起设置、是否刚从空闲恢复、是否切页/撤销、纠正顺序与重叠位置。此文件属于人工观察。" + [Environment]::NewLine,(New-Object Text.UTF8Encoding($true)))
    Write-Host '正在测试前收集硬件快照，完成后这些查询会全部退出。'
    Collect-Hardware $resultRoot $HardwareTimeoutSeconds
    Write-Host 'Draw3 与 UI3 诊断包 5 即将启动。请手动书写、复现问题，再正常退出软件。后台采集期间无需打开其他调试设置。'
    if ($ZhaoxinProbe) { Write-Host '已选择在软件退出后运行兆芯离屏探针，最长 60 秒。' }
    if ($runMatrix) { Write-Host '已选择在软件退出后运行资源对照矩阵，最长 8 分钟。' }
    Write-Host '请保留本窗口，直到中文报告生成。'
    Write-Host ('结果目录: ' + $resultRoot)
    $argumentText='--draw3-performance "' + $resultRoot.TrimEnd('\') + '"'
    $configPath=Join-Path ([IO.Path]::GetDirectoryName($ExePath)) 'Inkeys\Config\main.json'
    $seeded=$ZhaoxinProbe -and (Initialize-PerfZhaoxinConfig $configPath)
    $settings=@{zhaoxin_probe=[bool]$ZhaoxinProbe; initialized_compatibility=[bool]$seeded; startup=(Get-PerfDrawSettings $configPath); shutdown=@{status='pending'}}
    Write-PerfJson (Join-Path $resultRoot 'draw3-settings.json') $settings
    Write-Host ('Draw3 启动配置：'+$settings.startup.mode+'。实际设备及兼容上传见报告。')
    # 硬件采集可能持续较长时间，启动前再次按清单核验并持有只读句柄，防止目标中途被替换。
    $lockedExe=[IO.File]::OpenRead($ExePath)
    try {
        if ((Get-PerfSha256 $ExePath) -cne $exeHash) { throw '硬件采集期间 EXE 已变化，已取消启动' }
        $bootstrap=Start-Process -FilePath $ExePath -WorkingDirectory (Split-Path -Parent $ExePath) -ArgumentList $argumentText -PassThru -RedirectStandardOutput (Join-Path $resultRoot 'bootstrap.stdout.txt') -RedirectStandardError (Join-Path $resultRoot 'bootstrap.stderr.txt')
    } finally { $lockedExe.Dispose() }
    $bootstrapHandle=$bootstrap.Handle
    $collectorStatus=Wait-PerfFinalProcess $resultRoot $ExePath $LaunchTimeoutSeconds $CaptureTimeoutSeconds
    $bootstrapExit=$null
    if ($bootstrap.HasExited) { $bootstrap.WaitForExit(); $bootstrapExit=$bootstrap.ExitCode }
    $collectorStatus['bootstrap_pid']=$bootstrap.Id; $collectorStatus['bootstrap_exit_code']=$bootstrapExit; $collectorStatus['ended_utc']=[DateTime]::UtcNow.ToString('o')
    Write-PerfJson (Join-Path $resultRoot 'collector-status.json') $collectorStatus
    $logCopied=Copy-CurrentLogs $resultRoot $ExePath $collectorStatus['completion']
    $stopped=$collectorStatus['product_stopped_confirmed'] -eq $true
    if ($stopped) { $settings.shutdown=Get-PerfDrawSettings $configPath }
    else { $settings.shutdown=@{status='stop_unconfirmed'} }
    $settings.log_copied=$logCopied
    Write-PerfJson (Join-Path $resultRoot 'draw3-settings.json') $settings
    $normalShutdown=$false
    if ($collectorStatus['completion'] -and $collectorStatus['completion']['normal_shutdown'] -is [bool]) {
        $normalShutdown=$collectorStatus['completion']['normal_shutdown'] -and $collectorStatus['product_exit_code'] -eq 0 -and $collectorStatus['status'] -ne 'failed' -and $collectorStatus['reason'] -ne 'restart_requested'
    }
    $postTestFailed=$false; $skipReason='not_requested'
    if ($SkipResourceProbes) { $skipReason='explicit_skip_resource_probes' }
    if ($ZhaoxinProbe) {
        $probe=Invoke-PerfZhaoxinProbe $resultRoot (Join-Path $scriptDirectory 'zhaoxin-probe.exe') $manifest['tool_sha256']['zhaoxin-probe.exe'] $stopped $normalShutdown $names
        Write-Host ('兆芯探针状态: '+$probe.status+'，退出码 '+$probe.exit_code+' '+$probe.reason)
        $postTestFailed=$probe.status -ne 'completed'
        if ($runMatrix -and $probe['stopped_confirmed'] -eq $false) { $runMatrix=$false; $skipReason='zhaoxin_worker_stop_unconfirmed' }
    }
    # 默认只写跳过原因供离线分析，不启动资源 worker。旧 Skip 开关保留并优先。
    $matrix=Invoke-PerfResourceMatrix $resultRoot $ExePath $sessionId $exeHash $stopped $normalShutdown (-not $runMatrix) 20 480 @() $names $skipReason
    if ($runMatrix) {
        Write-Host ('资源矩阵状态: '+$matrix.status+'，'+$matrix.reason)
        if ($matrix.status -ne 'complete') { $postTestFailed=$true }
    }
    # 软件仍运行时不读尚未封口的原始数据，离线报告只能保留 incomplete。
    & (Join-Path $scriptDirectory 'Analyze-Draw3-Performance.ps1') -CaptureRoot $resultRoot
    $analysisExit=$LASTEXITCODE
    $zipOk=-not $Zip
    if ($Zip) {
        if (Get-Command Compress-Archive -ErrorAction SilentlyContinue) {
            try { Compress-Archive -LiteralPath $resultRoot -DestinationPath ($resultRoot + '.zip') -ErrorAction Stop; $zipOk=$true; Write-Host ('压缩包: ' + $resultRoot + '.zip') }
            catch { Write-PerfJson (Join-Path $resultRoot 'zip-status.json') @{status='unavailable'; reason=$_.Exception.Message} }
        } else { Write-PerfJson (Join-Path $resultRoot 'zip-status.json') @{status='unavailable'; reason='此 PowerShell 没有 Archive 模块；完整结果目录仍可手动压缩'} }
    }
    Write-Host ('软件握手状态为 ' + $collectorStatus['status'] + '，采集结果请查看 report.md')
    if (-not $zipOk) { Write-Warning ('压缩失败，请手动压缩结果目录：'+$resultRoot) }
    if (-not $zipOk -or $settings.startup.status -eq 'unavailable' -or $settings.shutdown.status -eq 'unavailable' -or $collectorStatus['status'] -ne 'completed' -or -not $logCopied -or $analysisExit -ne 0 -or $postTestFailed) { exit 2 }
    exit 0
} catch {
    Write-Host ('诊断包错误: ' + $_.Exception.Message)
    if ($resultRoot) { Write-PerfJson (Join-Path $resultRoot 'collector-status.json') @{status='failed'; reason=$_.Exception.Message; ended_utc=[DateTime]::UtcNow.ToString('o')} }
    exit 1
} finally { if ($bootstrap) { $bootstrap.Dispose() } }
