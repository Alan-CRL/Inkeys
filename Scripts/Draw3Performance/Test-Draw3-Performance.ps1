#requires -Version 5.1
param([string]$OutputRoot='')
$ErrorActionPreference='Stop'
$scriptDirectory=Split-Path -Parent $MyInvocation.MyCommand.Path
. (Join-Path $scriptDirectory 'Performance.Common.ps1')
if (-not $OutputRoot) { $OutputRoot=Join-Path $scriptDirectory '..\..\Build\Draw3PerformanceTests' }
$OutputRoot=[IO.Path]::GetFullPath($OutputRoot)
$testRoot=Join-Path $OutputRoot ('offline-'+[Guid]::NewGuid().ToString('N'))
[void][IO.Directory]::CreateDirectory($testRoot)
$passes=New-Object Collections.ArrayList
function Assert([bool]$Condition,[string]$Name) { if (-not $Condition) { throw ('断言失败: '+$Name) }; [void]$passes.Add($Name) }
function Copy-Map($Original) { $map=@{}; foreach ($key in $Original.Keys) {$map[$key]=$Original[$key]}; return $map }
$frameColumns=('frame_serial,start_qpc,end_qpc,present_return_qpc,active_chain,idle_boundary,physical_before,physical_after,width,height,reason_flags,command_count,down_count,consumed_count,terminal_count,tool_mask,dirty_left,dirty_top,dirty_right,dirty_bottom,present_attempted,present_api_attempted,present_succeeded,present_hresult,present_mode,output_target,output_revision,content_revision,full_present,thread_cpu_ms,control_qpc,ingress_qpc,model_reset_qpc,model_update_qpc,model_predict_qpc,geometry_qpc,snapshot_qpc,composite_qpc,upload_map_qpc,upload_copy_qpc,draw_submit_qpc,present_qpc,ulw_copy_submit_qpc,ulw_map_qpc,ulw_rows_qpc,ulw_update_qpc,deadline_wait_qpc,idle_wait_qpc,stage_observed_mask,stage_invalid_mask,upload_bytes,draw_calls,map_calls,map_failures,discard_maps,no_overwrite_maps,device_epoch' -split ',')
$inputColumns=('callback_token,phase,tablet_context_id,contact_id,packet_count,device_type,callback_entry_qpc,source_qpc,published_qpc,callback_end_qpc,publication_succeeded,callback_outcome,record_id,generation,sequence,admission_revision,consume_qpc,process_end_qpc,adopt_qpc,raster_qpc,stored_qpc,present_return_qpc,frame_serial,workspace_id,page_id,scene_generation,raster_generation,output_generation,output_target,output_revision,content_token,item_token,proof_kind,proof_supported,proof_valid,outcome' -split ',')
$gpuColumns=('frame_serial,device_epoch,status,frequency,geometry_begin,geometry_end,composite_begin,composite_end,readback_begin,readback_end,hresult' -split ',')
$frameColumns+=('prior_ingress_qpc,prior_model_reset_qpc,prior_model_update_qpc,prior_model_predict_qpc,prior_upload_map_qpc,prior_upload_copy_qpc,prior_draw_submit_qpc,prior_stage_observed_mask,prior_stage_invalid_mask,prior_upload_bytes,prior_draw_calls,prior_map_calls,prior_down_count,prior_consumed_count,prior_tool_mask' -split ',')
$inputColumns+='effective_tool'
function Write-Csv([string]$Path,$Columns,$Rows) {
    $writer=New-Object IO.StreamWriter($Path,$false,(New-Object Text.UTF8Encoding($true)))
    try { $writer.WriteLine(($Columns -join ',')); foreach ($row in $Rows) { $cells=@(); foreach ($column in $Columns) { $cells+=('"'+([string]$row[$column]).Replace('"','""')+'"') }; $writer.WriteLine(($cells -join ',')) } }
    finally { $writer.Dispose() }
}
function Frame([long]$Serial,[long]$Start,[long]$Duration,[long]$Chain=1,[int]$Idle=0) {
    $row=@{}; foreach ($column in $frameColumns) { $row[$column]=0 }
    $row.frame_serial=$Serial; $row.start_qpc=$Start; $row.end_qpc=$Start+$Duration; $row.present_return_qpc=$Start+$Duration-[Math]::Min(2,$Duration)
    $row.active_chain=$Chain; $row.idle_boundary=$Idle; $row.physical_before=1; $row.physical_after=1; $row.width=1920; $row.height=1080
    $row.present_attempted=1; $row.present_api_attempted=1; $row.present_succeeded=1; $row.device_epoch=1; $row.output_revision=1; $row.present_mode=1
    $row.draw_calls=1; $row.geometry_qpc=[long]($Duration*0.6); $row.model_update_qpc=[long]($Duration*0.4); $row.present_qpc=[long]($Duration*0.2)
    $row.stage_observed_mask=2088; $row.thread_cpu_ms=''; return $row
}
function Input([long]$Token,[int]$Phase,$Frame) {
    $row=@{}; foreach ($column in $inputColumns) { $row[$column]=0 }
    $start=[long]$Frame.start_qpc
    $row.callback_token=$Token; $row.phase=$Phase; $row.packet_count=3; $row.callback_entry_qpc=$start+1; $row.source_qpc=$start+1
    $row.published_qpc=$start+2; $row.callback_end_qpc=$start+3; $row.publication_succeeded=1; $row.callback_outcome='published'
    $row.record_id=1; $row.generation=1; $row.sequence=$Token*2; $row.admission_revision=1
    $row.consume_qpc=$start+3; $row.process_end_qpc=$start+6; $row.adopt_qpc=$start+4; $row.raster_qpc=$start+5
    $row.present_return_qpc=$Frame.present_return_qpc; $row.frame_serial=$Frame.frame_serial
    $row.workspace_id=1; $row.page_id=1; $row.scene_generation=1; $row.raster_generation=1; $row.output_generation=1; $row.output_revision=1
    $row.content_token=1; $row.proof_kind=1; $row.proof_supported=1; $row.proof_valid=1; $row.outcome='confirmed_software_present'
    if ($Phase -eq 2) { $row.proof_kind=2; $row.item_token=1; $row.stored_qpc=$start+10; $row.raster_qpc=0 }
    return $row
}
$baseFrames=@((Frame 1 100 10),(Frame 2 120 10 1 1),(Frame 3 1000 10 2),(Frame 4 1030 100 2))
$baseInputs=@((Input 1 0 $baseFrames[0]),(Input 2 1 $baseFrames[1]),(Input 3 2 $baseFrames[3]))
$baseGpu=@(@{frame_serial=1;device_epoch=1;status='ready';frequency=1000000;geometry_begin=1000;geometry_end=3000;composite_begin=0;composite_end=0;readback_begin=0;readback_end=0;hresult=0},@{frame_serial=2;device_epoch=1;status='pending';frequency=0;geometry_begin=0;geometry_end=0;composite_begin=0;composite_end=0;readback_begin=0;readback_end=0;hresult=0})
function Capture([string]$Name,$Frames=$baseFrames,$Inputs=$baseInputs,$Gpu=$baseGpu,[int]$Dropped=0) {
    $root=Join-Path $testRoot $Name; [void][IO.Directory]::CreateDirectory($root)
    $hostPath=Join-Path $root 'host-0001'; [void][IO.Directory]::CreateDirectory($hostPath)
    $session=@{schema_version=1;qpc_frequency=1000;status='complete';exported=$true;unavailable=$false;frames_seen=$Frames.Length+$Dropped;frames_retained=$Frames.Length;frames_dropped=$Dropped;inputs_seen=$Inputs.Length;inputs_retained=$Inputs.Length;inputs_dropped=0;receipts_seen=$Inputs.Length;receipts_retained=$Inputs.Length;receipts_dropped=0;invalid_intervals=0;proof_overflow=0;gpu_status='available';payload_budget_bytes=33554432;allocated_payload_bytes=1024;legacy_payload_upper_bound_bytes=33554432;disabled_path_contract='null gate'}
    Write-PerfJson (Join-Path $hostPath 'session.json') $session
    Write-PerfJson (Join-Path $hostPath 'initialization.json') @{schema_version=1;actual_driver_type=1;presenter_mode=1;adapter_available=$true;adapter_description='Synthetic';events=@(@{stage='graphics';start_qpc=1;end_qpc=5;hresult=0;succeeded=$true})}
    Write-Csv (Join-Path $hostPath 'frames.csv') $frameColumns $Frames
    Write-Csv (Join-Path $hostPath 'input-events.csv') $inputColumns $Inputs
    Write-Csv (Join-Path $hostPath 'gpu.csv') $gpuColumns $Gpu
    $facts=[Draw3PerfWire]::ProcessIdentity($PID)
    $launch=@{schema_version=1;session_id=$Name;final_pid=$PID;process_start_filetime_utc=$facts[1];process_start_time=[DateTime]::FromFileTimeUtc([long]$facts[1]).ToString('o');exe_path=$facts[0];output_directory=$root;status='started'}
    Write-PerfJson (Join-Path $root 'launch.json') $launch
    $finish=Copy-Map $launch; $finish.status='completed'; $finish.reason='normal_exit'; $finish.exit_code=0; $finish.export_succeeded=$true; $finish.capture_complete=$true
    $finish.export_status=@{host_runs=1;exported_host_runs=1;frames_seen=$Frames.Length+$Dropped;frames_retained=$Frames.Length;frames_dropped=$Dropped;inputs_seen=$Inputs.Length;inputs_retained=$Inputs.Length;inputs_dropped=0;receipts_seen=$Inputs.Length;receipts_retained=$Inputs.Length;receipts_dropped=0;proof_overflow=0}
    if ($Dropped -gt 0) { $finish.status='incomplete'; $finish.reason='capacity_exhausted'; $finish.capture_complete=$false }
    Write-PerfJson (Join-Path $root 'completion.json') $finish
    return $root
}
function Test-OrdinaryLogs($CollectorAst) {
    # 只运行采集器原函数。目录混入其他实例、同 PID 旧文件及正文里的 PID，均不得补收。
    $copyFunction=$CollectorAst.Find({param($node) $node -is [Management.Automation.Language.FunctionDefinitionAst] -and $node.Name -eq 'Copy-CurrentLogs'},$true)
    . ([scriptblock]::Create($copyFunction.Extent.Text))
    $dir=Join-Path $testRoot '统一日志 test'
    $logs=Join-Path $dir 'Inkeys\Logs'
    [void][IO.Directory]::CreateDirectory($logs)
    $name='2026-12-27T09-00-00_1.log'
    $owner=Join-Path $logs $name
    $foreign=Join-Path $logs '2026-12-27T09-00-00.log'
    $old=Join-Path $logs '2026-12-27T08-00-00.log'
    $empty=Join-Path $logs '2026-12-27T09-00-01.log'
    $large=Join-Path $logs '2026-12-27T09-00-02.log'
    $header=@('==== Inkeys session start ====','time=2026-12-27T09:00:00 timezone=UTC','edition=test','arch=x64 targetArch=x64 os=test pid=123 userId=test','本轮') -join [Environment]::NewLine
    [IO.File]::WriteAllText($owner,$header)
    [IO.File]::WriteAllText($foreign,($header.Replace('pid=123 ','pid=1234 ')+[Environment]::NewLine+'正文 pid=123 userId=test'))
    [IO.File]::WriteAllText($old,$header)
    [IO.File]::SetCreationTimeUtc($old,[DateTime]::UtcNow.AddDays(-1))
    [IO.File]::WriteAllText($empty,'')
    $stream=[IO.File]::OpenWrite($large)
    try { $stream.SetLength(16777217) } finally { $stream.Dispose() }
    foreach ($case in @('owner','missing_completion','missing_field','blank','missing_file','empty','budget','foreign','old','outside','copy_failed')) {
        $root=Join-Path $dir $case
        [void][IO.Directory]::CreateDirectory($root)
        $completion=@{log_file=$owner;final_pid=123L;process_start_filetime_utc=[DateTime]::UtcNow.AddMinutes(-1).ToFileTimeUtc().ToString()}
        $destination=Join-Path $root 'ordinary-logs'
        $target=Join-Path $destination ('00-'+$name)
        $reason=''
        switch ($case) {
            'missing_completion' { $completion=$null; $reason='completion.json' }
            'missing_field' { $completion.Remove('log_file'); $reason='缺少 completion.log_file' }
            'blank' { $completion.log_file=' '; $reason='completion.log_file 为空' }
            'missing_file' { $completion.log_file=Join-Path $logs '2026-12-27T09-00-03.log'; $reason='文件缺失' }
            'empty' { $completion.log_file=$empty; $reason='0 字节' }
            'budget' { $completion.log_file=$large; $reason='16 MiB' }
            'foreign' { $completion.log_file=$foreign; $reason='PID' }
            'old' { $completion.log_file=$old; $reason='早于最终进程' }
            'outside' { $completion.log_file=Join-Path $dir $name; [IO.File]::WriteAllText($completion.log_file,$header); $reason='目录' }
            'copy_failed' { [void][IO.Directory]::CreateDirectory($target) }
        }
        $output=@(Copy-CurrentLogs $root (Join-Path $dir 'Inkeys.exe') $completion 6>&1)
        $index=Read-PerfJson (Join-Path $root 'ordinary-log-index.json')
        $entry=$index['files'][0]
        $files=@(Get-ChildItem -LiteralPath $destination -File -ErrorAction SilentlyContinue)
        Assert ($index['files'].Count -eq 1 -and $index['byte_budget'] -eq 16777216) ('single log decision '+$case)
        if ($case -eq 'owner') {
            Assert ($output[-1] -eq $true -and $entry['status'] -ceq 'copied_final_owner' -and $entry['name'] -ceq $name -and $entry['bytes'] -is [long] -and $entry['bytes'] -eq $files[0].Length) 'owner index name and byte count'
            Assert ($files.Count -eq 1 -and $files[0].FullName -eq $target -and (Get-PerfSha256 $target) -eq (Get-PerfSha256 $owner)) 'only identical 00-owner copy'
        } else {
            Assert ($output[-1] -eq $false -and $files.Count -eq 0 -and $entry['status'] -ceq 'owner_log_unavailable' -and $entry['reason'] -and $entry['reason'].Contains($reason) -and ([string]$output[0]).Contains($entry['reason'])) ('owner log console and index failure '+$case)
        }
    }
}
function Analyze([string]$Root) {
    & (Join-Path $scriptDirectory 'Analyze-Draw3-Performance.ps1') -CaptureRoot $Root
    $result=Read-PerfJson (Join-Path $Root 'summary.json')
    Assert (($LASTEXITCODE -eq 0) -eq ($result['status'] -eq 'complete')) ('退出码对应完整性 '+[IO.Path]::GetFileName($Root))
    return $result
}
try {
    $cfg=Join-Path $testRoot '配置测试\main.json'
    Assert ((Get-PerfDrawSettings $cfg).status -eq 'missing' -and -not [IO.File]::Exists($cfg)) 'ordinary capture does not seed settings'
    Assert ((Initialize-PerfZhaoxinConfig $cfg) -and (Get-PerfDrawSettings $cfg).mode -eq '硬件加速（兼容一）') 'fresh Zhaoxin compatibility'
    foreach ($choice in 0..3) {
        Write-PerfJson $cfg @{Experimental=@{Inkeys3=@{Draw3=@{RenderAcceleration=$choice;EnableZhaoxinCompatibility=$false;Private='secret'}}}}
        $before=Get-PerfSha256 $cfg
        $snap=Get-PerfDrawSettings $cfg
        Assert (-not (Initialize-PerfZhaoxinConfig $cfg) -and (Get-PerfSha256 $cfg) -eq $before -and $snap.options.Count -eq 2 -and $snap.options.RenderAcceleration -eq $choice -and $snap.options.EnableZhaoxinCompatibility -eq $false) ('preserve mode and filter settings '+$choice)
    }
    [IO.File]::WriteAllText($cfg,'broken')
    Assert (-not (Initialize-PerfZhaoxinConfig $cfg) -and (Get-PerfDrawSettings $cfg).status -eq 'unavailable') 'preserve invalid settings'
    $round=[Draw3PerfWire]::Parse([Draw3PerfWire]::Json(@{text="中文`r`n引号`"反斜杠\";number=1.25;empty=$null;list=@(1,2)}))
    Assert ($round['text'] -eq "中文`r`n引号`"反斜杠\" -and $round['list'].Count -eq 2) 'JSON Unicode/escape/null roundtrip'
    $rejected=$false; try { [void][Draw3PerfWire]::Parse('{"final_pid":1,"final_pid":2}') } catch {$rejected=$true}; Assert $rejected 'JSON duplicate identity rejected'
    $rejected=$false; try { [void][Draw3PerfWire]::Parse('{"v":NaN}') } catch {$rejected=$true}; Assert $rejected 'JSON NaN rejected'
    foreach ($literal in @('true','"1"','1.4','1.0')) {
        $record=[Draw3PerfWire]::Parse('{"schema_version":'+$literal+'}'); $rejected=$false
        try { [void](Get-PerfJsonInteger $record 'schema_version' 1 1) } catch {$rejected=$true}
        Assert $rejected ('typed JSON integer rejects '+$literal)
    }
    $s=Analyze (Capture 'success')
    Assert ($s['status'] -eq 'complete' -and $s['totals']['frames_valid'] -eq 4 -and $s['totals']['frames_csv_rows'] -eq 4) 'success exact frame denominators'
    Assert ($s['distributions']['frame_work']['p95_ms'] -eq 100 -and $null -eq $s['distributions']['frame_work']['p99_ms']) 'nearest rank P95 and sparse P99 null'
    Assert ($s['distributions']['active_interval']['count'] -eq 2 -and $s['distributions']['active_interval']['max_ms'] -eq 30) 'idle does not join 880 ms interval'
    Assert ($s['distributions']['successful_present_interval']['count'] -eq 2) 'success Present idle boundary'
    Assert ($s['input_phases']['Down']['confirmed'] -eq 1 -and $s['input_phases']['Move']['confirmed'] -eq 1 -and $s['input_phases']['Up']['confirmed'] -eq 1) 'Down Move Up separately confirmed'
    Assert ($s['distributions']['input_Down_callback_present']['p95_ms'] -eq 7 -and $s['distributions']['input_Up_callback_present']['p95_ms'] -eq 97) 'exact callback to software Present latency'
    Assert ($s['distributions']['input_Down_source_present']['p95_ms'] -eq 7 -and $s['distributions']['input_Down_callback_total']['p95_ms'] -eq 2) 'source age and whole callback separately measured'
    Assert ($s['distributions']['input_Up_consume_store']['p95_ms'] -eq 7 -and $s['distributions']['input_Up_consume_raster']['count'] -eq 0) 'Stored Up without fabricated raster'
    Assert ($s['distributions']['input_Down_consume_process_inclusive']['p95_ms'] -eq 3 -and $s['distributions']['input_Down_consume_adopt_inclusive']['p95_ms'] -eq 1) 'process_end later than adopt independent inclusive stages'
    Assert ($s['distributions']['gpu_geometry_command_interval']['p95_ms'] -eq 2 -and $s['distributions']['gpu_composite_command_interval']['count'] -eq 0) 'GPU unknown endpoints are null'
    Assert ($s['distributions']['cpu_geometry']['p95_ms'] -eq 60 -and $s['distributions']['cpu_model_update']['p95_ms'] -eq 40 -and $s['distributions']['frame_work']['p95_ms'] -eq 100) 'nested CPU stage stats not added to total'
    Assert ($s['input_tool_phases']['Pen:Move']['callback_present']['p95_ms'] -eq 7 -and $s['input_tool_phases']['Pen:Move']['consumed'] -eq 1) 'actual tool grouped consumption and software latency'
    $top=@(Import-Csv (Join-Path $testRoot 'success\top-long-frames.csv')); Assert ($top[0].frame_serial -eq '4' -and [double]$top[0].work_ms -eq 100) 'top frames sorted by actual work'
    $relocated=Join-Path $testRoot 'renamed portable result'; Copy-Item -LiteralPath (Join-Path $testRoot 'success') -Destination $relocated -Recurse
    $s=Analyze $relocated; Assert ($s['status'] -eq 'complete' -and $s['session_id'] -eq 'success' -and $s['capture_identity_verified'] -eq $true) 'offline relocation retains original capture identity'
    $badIdentityRoot=Capture 'typed-bad-launch'; $badIdentity=Read-PerfJson (Join-Path $badIdentityRoot 'launch.json'); $badIdentity['schema_version']=$true; Write-PerfJson (Join-Path $badIdentityRoot 'launch.json') $badIdentity
    $s=Analyze $badIdentityRoot; Assert ($s['status'] -eq 'incomplete' -and $s['capture_identity_verified'] -eq $false -and $s['input_phases']['Down']['confirmed'] -eq 0) 'bad handshake scalar cannot confirm landing'
    $priorFrames=@($baseFrames | ForEach-Object {Copy-Map $_}); $priorFrames[0].prior_ingress_qpc=700; $priorFrames[0].prior_model_reset_qpc=650; $priorFrames[0].prior_stage_observed_mask=6; $priorFrames[0].prior_down_count=1; $priorFrames[0].prior_consumed_count=1
    $priorRoot=Capture 'slow-prior-down' $priorFrames
    $s=Analyze $priorRoot; $top=@(Import-Csv (Join-Path $priorRoot 'top-long-frames.csv'))
    Assert ($s['distributions']['cpu_prior_model_reset']['p95_ms'] -eq 650 -and $s['distributions']['frame_work']['p95_ms'] -eq 100 -and $top[0].frame_serial -eq '1' -and [double]$top[0].diagnostic_peak_ms -eq 700) 'pre-frame first Down cost stays separate and appears in long-frame table'
    $gapFrames=@(); for ($i=1;$i -le 104;$i++) {$gapFrames+=(Frame $i ($i*20) 10)}; $gapFrames+=(Frame 105 2610 10)
    $gapRoot=Capture 'low-work-long-interval' $gapFrames @() @(); $s=Analyze $gapRoot; $top=@(Import-Csv (Join-Path $gapRoot 'top-long-frames.csv'))
    Assert ($s['distributions']['frame_work']['max_ms'] -eq 10 -and $s['distributions']['active_interval']['max_ms'] -eq 530 -and $s['distributions']['successful_present_interval']['max_ms'] -eq 530) 'interval stall remains separate from low frame work'
    Assert ($top.Length -eq 100 -and $top[0].frame_serial -eq '105' -and [double]$top[0].diagnostic_peak_ms -eq 530 -and [double]$top[0].work_ms -eq 10) 'interval-only stall retained beyond first 100 frame candidates'
    $gapReport=[IO.File]::ReadAllText((Join-Path $gapRoot 'report.md'),[Text.Encoding]::UTF8)
    Assert ($gapReport.Contains('活动/成功呈现间隔 ≥50 ms') -and -not $gapReport.Contains('样本的首笔/前置阶段')) 'report distinguishes interval stall from prior cost'
    $unavailableRoot=Capture 'host-unavailable'; $session=Read-PerfJson (Join-Path $unavailableRoot 'host-0001\session.json'); $session['unavailable']=$true; $session['status']='unavailable'; Write-PerfJson (Join-Path $unavailableRoot 'host-0001\session.json') $session
    $s=Analyze $unavailableRoot; Assert ($s['status'] -eq 'incomplete' -and $s['input_phases']['Down']['confirmed'] -eq 0) 'Host unavailable cannot be empty-data PASS or landing'
    $failedFrames=@($baseFrames | ForEach-Object {Copy-Map $_}); $failedFrames[1].present_succeeded=0; $failedFrames[1].present_hresult=-2005270523
    $failedInputs=@($baseInputs | ForEach-Object {Copy-Map $_}); $failedInputs[1].proof_valid=0; $failedInputs[1].outcome='present_failed'
    $s=Analyze (Capture 'failed-present' $failedFrames $failedInputs)
    Assert ($s['totals']['present_failure'] -eq 1 -and $s['input_phases']['Move']['confirmed'] -eq 0 -and $s['input_phases']['Move']['consumed'] -eq 1) 'failed Present retains consumption not landing'
    $preparationFrames=@($failedFrames | ForEach-Object {Copy-Map $_}); $preparationFrames[1].present_api_attempted=0
    $s=Analyze (Capture 'present-preparation-failure' $preparationFrames $failedInputs)
    Assert ($s['totals']['present_preparation_failure'] -eq 1 -and $s['totals']['present_noop'] -eq 0 -and $s['totals']['present_failure'] -eq 0) 'Map Copy preparation failure is not noop'
    $s=Analyze (Capture 'forged-failed-proof' $failedFrames $baseInputs)
    Assert ($s['status'] -eq 'incomplete' -and $s['input_phases']['Move']['confirmed'] -eq 0) 'failed Present success claim rejected'
    $noopFrames=@($baseFrames | ForEach-Object {Copy-Map $_}); $noopFrames[1].present_succeeded=0; $noopFrames[1].present_api_attempted=0
    $s=Analyze (Capture 'noop-proof' $noopFrames)
    Assert ($s['input_phases']['Move']['confirmed'] -eq 0 -and $s['totals']['present_noop'] -eq 1) 'noop cannot confirm landing'
    $stale=@($baseInputs | ForEach-Object {Copy-Map $_}); $stale[1].output_revision=999
    $s=Analyze (Capture 'stale-output' $baseFrames $stale); Assert ($s['input_phases']['Move']['confirmed'] -eq 0) 'stale output identity rejected'
    $stale[1].output_revision=1; $stale[1].frame_serial=999
    $s=Analyze (Capture 'uncorrelated' $baseFrames $stale); Assert ($s['input_phases']['Move']['confirmed'] -eq 0) 'uncorrelated frame not nearest-time matched'
    $stale[1].frame_serial=2; $stale[1].sequence=3
    $s=Analyze (Capture 'odd-sequence' $baseFrames $stale); Assert ($s['input_phases']['Move']['confirmed'] -eq 0) 'odd sequence identity rejected'
    $duplicate=Copy-Map $baseInputs[1]; $duplicate.callback_token=4
    $s=Analyze (Capture 'duplicate-publication' $baseFrames ($baseInputs+@($duplicate)))
    Assert ($s['input_phases']['Move']['confirmed'] -eq 1 -and $s['distributions']['input_Move_callback_present']['count'] -eq 1) 'duplicate publication different callback token rejected'
    $unconsumed=@($baseInputs | ForEach-Object {Copy-Map $_}); $unconsumed[1].consume_qpc=0; $unconsumed[1].process_end_qpc=0; $unconsumed[1].adopt_qpc=0; $unconsumed[1].raster_qpc=0; $unconsumed[1].present_return_qpc=0; $unconsumed[1].proof_valid=0; $unconsumed[1].outcome='published_not_consumed'
    $s=Analyze (Capture 'missing-receipt' $baseFrames $unconsumed); Assert ($s['input_phases']['Move']['consumed'] -eq 0 -and $s['input_phases']['Move']['confirmed'] -eq 0 -and $s['input_phases']['Move']['outcomes']['published_not_consumed'] -eq 1) 'missing receipt never landing'
    $cancelled=@($baseInputs | ForEach-Object {Copy-Map $_}); $cancelled[2].callback_outcome='cancelled'; $cancelled[2].outcome='cancelled'; $cancelled[2].proof_valid=0; $cancelled[2].proof_supported=0
    $s=Analyze (Capture 'cancelled-published' $baseFrames $cancelled); Assert ($s['input_phases']['Up']['consumed'] -eq 1 -and $s['input_phases']['Up']['confirmed'] -eq 0) 'cancel callback may publish closure without landing'
    $unsupported=@($baseInputs | ForEach-Object {Copy-Map $_}); $unsupported[1].proof_valid=0; $unsupported[1].proof_supported=0; $unsupported[1].outcome='proof_unsupported'
    $s=Analyze (Capture 'unsupported' $baseFrames $unsupported)
    Assert ($s['input_phases']['Move']['unsupported'] -eq 1 -and $s['distributions']['input_Move_callback_present']['count'] -eq 0 -and $s['distributions']['input_Move_callback_consume']['count'] -eq 1) 'unsupported latency null consumption retained'
    $s=Analyze (Capture 'dropped' $baseFrames $baseInputs $baseGpu 7)
    Assert ($s['status'] -eq 'incomplete' -and $s['totals']['frames_seen'] -eq 11 -and $s['totals']['frames_dropped'] -eq 7 -and $s['distributions']['frame_work']['count'] -eq 4) 'dropped prefix denominators not PASS'
    $badFrames=@($baseFrames | ForEach-Object {Copy-Map $_}); $badFrames[3].end_qpc='NaN'
    $s=Analyze (Capture 'invalid-number' $badFrames)
    Assert ($s['totals']['frames_csv_rows'] -eq 4 -and $s['totals']['frames_invalid'] -eq 1 -and $s['totals']['frames_valid'] -eq 3) 'invalid numeric one row counted once'
    $badInputs=@($baseInputs | ForEach-Object {Copy-Map $_}); $badInputs[0].published_qpc=100
    $s=Analyze (Capture 'negative-one-tick' $baseFrames $badInputs)
    Assert ($s['input_phases']['Down']['confirmed'] -eq 0 -and $s['distributions']['input_Down_callback_publish']['count'] -eq 0) 'negative tick not clamped zero'
    $missing=Capture 'missing-csv'; [IO.File]::Delete((Join-Path $missing 'host-0001\input-events.csv'))
    $s=Analyze $missing; Assert ($s['status'] -eq 'incomplete' -and $s['totals']['input_csv_rows'] -eq 0) 'missing CSV incomplete not zero-latency PASS'
    $missing=Capture 'missing-completion'; [IO.File]::Delete((Join-Path $missing 'completion.json'))
    $s=Analyze $missing; Assert ($s['status'] -eq 'incomplete') 'completion required'
    $invalidSession=Capture 'invalid-session'; [IO.File]::WriteAllText((Join-Path $invalidSession 'host-0001\session.json'),'{"schema_version":1,"schema_version":2}')
    $s=Analyze $invalidSession; Assert ($s['status'] -eq 'incomplete') 'malformed session report remains readable'
    $zeroFrame=Frame 1 100 0; $zeroFrame.stage_observed_mask=32; $zeroFrame.geometry_qpc=0; $zeroFrame.thread_cpu_ms='0'
    $s=Analyze (Capture 'zero-observed' @($zeroFrame) @() @())
    Assert ($s['distributions']['cpu_geometry']['count'] -eq 1 -and $s['distributions']['cpu_geometry']['p50_ms'] -eq 0 -and $s['distributions']['owner_thread_cpu']['count'] -eq 1) 'observed zero retained as finite sample'
    $s=Analyze (Capture 'no-data' @() @() @()); Assert ($s['status'] -eq 'no_data' -and $null -eq $s['distributions']['frame_work']['p50_ms']) 'no frames no fabricated zero FPS'
    $badGpu=@($baseGpu | ForEach-Object {Copy-Map $_}); $badGpu[0].device_epoch=2
    $s=Analyze (Capture 'gpu-stale-epoch' $baseFrames $baseInputs $badGpu); Assert ($s['totals']['gpu_invalid'] -eq 1 -and $s['distributions']['gpu_geometry_command_interval']['count'] -eq 0) 'GPU cross epoch rejected'
    $noRenderGpu=Copy-Map $baseGpu[0]; $noRenderGpu.frame_serial=32; $noRenderGpu.geometry_begin=0; $noRenderGpu.geometry_end=0
    $s=Analyze (Capture 'gpu-non-render' $baseFrames $baseInputs @($noRenderGpu)); Assert ($s['status'] -eq 'complete' -and $s['totals']['gpu_non_render_candidates'] -eq 1 -and $s['distributions']['gpu_geometry_command_interval']['count'] -eq 0) 'GPU empty non-render candidate is null not invalid frame'
    $missing=Capture 'missing-initialization'; [IO.File]::Delete((Join-Path $missing 'host-0001\initialization.json'))
    $s=Analyze $missing; Assert ($s['status'] -eq 'incomplete' -and $s['totals']['frames_valid'] -eq 4) 'missing init keeps partial frame evidence'
    $thousand=@(); for ($index=1;$index -le 1000;$index++) { $thousand+=(Frame $index (10000+$index*2000) $index) }
    $s=Analyze (Capture 'p99-1000' $thousand @() @())
    Assert ($s['distributions']['frame_work']['p95_ms'] -eq 950 -and $s['distributions']['frame_work']['p99_ms'] -eq 990) '1000 samples nearest-rank P99'
    $huge=Capture 'byte-budget'; $large=[IO.File]::OpenWrite((Join-Path $huge 'host-0001\frames.csv')); $large.SetLength(67108865); $large.Dispose()
    $s=Analyze $huge; Assert ($s['status'] -eq 'incomplete' -and $s['totals']['analysis_truncated'] -gt 0) 'CSV byte budget bounded refusal'
    . (Join-Path $scriptDirectory 'Tests/Test-V2-Fixtures.ps1')
    . (Join-Path $scriptDirectory 'Tests/Test-V3-Fixtures.ps1')
    . (Join-Path $scriptDirectory 'Tests/Test-V4-Fixtures.ps1')
    . (Join-Path $scriptDirectory 'Tests/Test-V5-Fixtures.ps1')
    Test-V5Draw3Input
    # 整个 mock 仅创建无窗口控制台 fixture，模拟 SuperTop 的初始退出和最终身份。
    $windowsPs=Join-Path $env:SystemRoot 'System32\WindowsPowerShell\v1.0\powershell.exe'
    foreach ($behavior in @('complete','missing_completion','wrong_identity','wrong_exe','wrong_completion','double_stream','late')) {
        $root=Join-Path $testRoot ('生命周期 空格 中文-'+$behavior); [void][IO.Directory]::CreateDirectory($root)
        Write-PerfJson (Join-Path $root 'collector-session.json') @{started_utc=[DateTime]::UtcNow.ToString('o')}
        $args='-NoLogo -NoProfile -NonInteractive -ExecutionPolicy Bypass -File "'+(Join-Path $scriptDirectory 'Tests\Fake-Bootstrap.ps1')+'" -Root "'+$root+'" -CommonPath "'+(Join-Path $scriptDirectory 'Performance.Common.ps1')+'" -FinalScript "'+(Join-Path $scriptDirectory 'Tests\Fake-Final.ps1')+'" -Behavior '+$behavior
        $bootstrap=Start-Process -FilePath $windowsPs -ArgumentList $args -WindowStyle Hidden -PassThru -RedirectStandardOutput (Join-Path $root 'bootstrap.stdout.txt') -RedirectStandardError (Join-Path $root 'bootstrap.stderr.txt')
        $ownHandle=$bootstrap.Handle; Assert ($bootstrap.WaitForExit(10000) -and $bootstrap.ExitCode -eq 0) ('bootstrap exit0 '+$behavior)
        $timeout=10; if ($behavior -eq 'late') { $timeout=1 }
        $result=Wait-PerfFinalProcess $root $windowsPs $timeout 10 25
        if (@('complete','double_stream') -contains $behavior) { Assert ($result.status -eq 'completed') ('final handshake '+$behavior) }
        else { Assert ($result.status -eq 'incomplete') ('lifecycle incomplete '+$behavior) }
        if ($behavior -eq 'late') { $childId=[int][IO.File]::ReadAllText((Join-Path $root 'fake-final-pid.txt')); $child=[Diagnostics.Process]::GetProcessById($childId); Assert (-not $child.HasExited) 'timeout does not kill final'; [void]$child.WaitForExit(10000); $child.Dispose() }
        if (@('wrong_identity','wrong_exe') -contains $behavior) { Start-Sleep -Milliseconds 1000 }
        if ($behavior -eq 'double_stream') { Assert (([IO.File]::ReadAllLines((Join-Path $root 'fake-final.stdout.txt'))).Length -eq 12000 -and ([IO.File]::ReadAllLines((Join-Path $root 'fake-final.stderr.txt'))).Length -eq 12000) 'both full streams no deadlock' }
        $bootstrap.Dispose()
    }
    $root=Join-Path $testRoot 'early-failure'; [void][IO.Directory]::CreateDirectory($root); Write-PerfJson (Join-Path $root 'launch-failure-123.json') @{session_id='early-failure';status='failed_before_final';reason='single_instance';final_pid=123}
    $result=Wait-PerfFinalProcess $root $windowsPs 2 0 25; Assert ($result.status -eq 'failed' -and $result.reason -eq 'single_instance') 'explicit early launch failure'
    $root=Capture 'old-process-launch'; Write-PerfJson (Join-Path $root 'collector-session.json') @{started_utc=[DateTime]::UtcNow.ToString('o')}
    $currentFacts=[Draw3PerfWire]::ProcessIdentity($PID); $result=Wait-PerfFinalProcess $root $currentFacts[0] 1 1 25
    Assert ($result.status -eq 'incomplete' -and $result.reason -like '*本次会话创建之前*') 'expired launch rejected'
    $badManifest=Join-Path $testRoot 'bad-manifest.json'; Write-PerfJson $badManifest @{schema_version=1;capture_schema=1;command_line='--draw3-performance';exe_sha256='wrong';script_sha256=@{}}
    & (Join-Path $scriptDirectory 'Run-Draw3-Performance.ps1') -ExePath $windowsPs -ManifestPath $badManifest -OutputRoot $testRoot
    Assert ($LASTEXITCODE -eq 1) 'manifest mismatch refused before any software launch'
    $hashes=@{}; foreach ($name in @('Performance.Common.ps1','Run-Draw3-Performance.ps1','Analyze-Draw3-Performance.ps1')) { $hashes[$name]=Get-PerfSha256 (Join-Path $scriptDirectory $name) }
    $validManifest=Join-Path $testRoot 'valid-manifest.json'; Write-PerfJson $validManifest @{schema_version=1;capture_schema=1;command_line='--draw3-performance';exe_sha256=(Get-PerfSha256 $currentFacts[0]);script_sha256=$hashes}
    & (Join-Path $scriptDirectory 'Run-Draw3-Performance.ps1') -ExePath $currentFacts[0] -ManifestPath $validManifest -OutputRoot $testRoot
    Assert ($LASTEXITCODE -eq 1) 'old manifest and non-capable executable cannot bypass launch gate'
    $root=Join-Path $testRoot 'hardware-query'; [void][IO.Directory]::CreateDirectory($root)
    & (Join-Path $scriptDirectory 'Run-Draw3-Performance.ps1') -HardwareQuery 'nonexistent' -CaptureRoot $root
    $hardware=Read-PerfJson (Join-Path $root 'hardware-nonexistent.json'); Assert ($hardware['status'] -eq 'unavailable' -and $hardware['errors'].Count -eq 1) 'hardware item failure explicit'
    $collectorTokens=$null; $collectorErrors=$null
    $collectorAst=[Management.Automation.Language.Parser]::ParseFile((Join-Path $scriptDirectory 'Run-Draw3-Performance.ps1'),[ref]$collectorTokens,[ref]$collectorErrors)
    # 只取实际参数声明和矩阵开关表达式，验证默认启动不调试、不自动输入，也不触发后测。
    $matrixGate=$collectorAst.Find({param($node) $node -is [Management.Automation.Language.AssignmentStatementAst] -and $node.Left.Extent.Text -eq '$runMatrix'},$true)
    $options=[scriptblock]::Create($collectorAst.ParamBlock.Extent.Text+[Environment]::NewLine+$matrixGate.Extent.Text+[Environment]::NewLine+'@{matrix=$runMatrix;probe=[bool]$ZhaoxinProbe}')
    $defaults=& $options; $optedIn=& $options -ResourceProbes -ZhaoxinProbe; $skipped=& $options -ResourceProbes -SkipResourceProbes
    Assert (-not $defaults.matrix -and -not $defaults.probe -and $optedIn.matrix -and $optedIn.probe -and -not $skipped.matrix) 'opt-in post tests and explicit skip override'
    Assert ($collectorAst.Extent.Text -notmatch 'LatencyDiag[.]exe|StressLoad[.]exe') 'manual collector does not start automatic input or stress tools'
    Test-OrdinaryLogs $collectorAst
    $hardwareFunction=$collectorAst.Find({param($node) $node -is [Management.Automation.Language.FunctionDefinitionAst] -and $node.Name -eq 'Collect-Hardware'},$true)
    . ([scriptblock]::Create($hardwareFunction.Extent.Text))
    $collectorScriptPath=Join-Path $scriptDirectory 'Tests\Fake-Hardware.ps1'
    $root=Join-Path $testRoot 'hardware-timeout'; [void][IO.Directory]::CreateDirectory($root)
    Collect-Hardware $root 5
    $hardware=Read-PerfJson (Join-Path $root 'hardware.json'); $states=@{}
    foreach ($query in $hardware['queries']) { $states[$query['query']]=$query['status'] }
    Assert ($hardware['queries'].Count -eq 6 -and $states['computer'] -eq 'timeout' -and $states['cpu'] -eq 'available' -and $states['gpu'] -eq 'partial' -and $states['os'] -eq 'unavailable') 'hardware timeout isolated and remaining fields continue'
    $cmdInfo=New-Object Diagnostics.ProcessStartInfo
    $cmdInfo.FileName=Join-Path $env:SystemRoot 'System32\cmd.exe'; $cmdInfo.Arguments='/c ""'+(Join-Path $scriptDirectory 'Run-Draw3-Performance.cmd')+'" "'+(Join-Path $testRoot 'missing.exe')+'""'
    $cmdInfo.UseShellExecute=$false; $cmdInfo.CreateNoWindow=$true; $cmdInfo.RedirectStandardInput=$true
    $cmdProcess=New-Object Diagnostics.Process; $cmdProcess.StartInfo=$cmdInfo; [void]$cmdProcess.Start(); $cmdProcess.StandardInput.WriteLine(''); $cmdProcess.StandardInput.Close()
    Assert ($cmdProcess.WaitForExit(10000) -and $cmdProcess.ExitCode -eq 1) 'CMD preserves PowerShell failure exit through pause'; $cmdProcess.Dispose()
    # 自造 PE 只提供静态能力，不执行。两套夹具都不依赖开发机当前 Build 目录中的工具版本。
    function Write-FixturePe([string]$Path,[string]$Architecture,$Literals,[string]$Marker='') {
        $pe=New-Object byte[] 1024
        $pe[0]=0x4d; $pe[1]=0x5a; $pe[0x3c]=0x80; $pe[0x80]=0x50; $pe[0x81]=0x45; $pe[0x84]=0x64
        if ($Architecture -eq 'arm64') { $pe[0x85]=0xaa } else { $pe[0x85]=0x86 }
        $text=[Text.Encoding]::Unicode.GetBytes(($Literals -join [char]0))
        [Array]::Copy($text,0,$pe,256,$text.Length)
        if ($Marker) {
            $text=[Text.Encoding]::ASCII.GetBytes('INKEYS_DRAW3_DIAGNOSTICS_V3'+[char]0+$Marker)
            [Array]::Copy($text,0,$pe,768,$text.Length)
        }
        [IO.File]::WriteAllBytes($Path,$pe)
    }
    $fakeExe=Join-Path $testRoot 'package-fixture.exe'
    $commands=@('--draw3-performance','--draw3-resource-probe','--draw3-resource-probe-list')
    $v5='INKEYS_DRAW3_DIAGNOSTICS_V5'
    foreach ($oldMarker in @('','INKEYS_DRAW3_DIAGNOSTICS_V4','INKEYS_DRAW3_DIAGNOSTICS_V50')) {
        Write-FixturePe $fakeExe 'arm64' $commands $oldMarker
        $rejected=$false; try { Test-PerfV5Capability $fakeExe } catch { $rejected=$true }
        Assert $rejected ('missing or non-v5 sentinel refused without launch '+$oldMarker)
    }
    Write-FixturePe $fakeExe 'arm64' @('--draw3-performance') $v5
    $rejected=$false; try { Test-PerfV5Capability $fakeExe } catch { $rejected=$true }
    Assert $rejected 'missing CLI refused without launch'
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    foreach ($arch in @('arm64','x64')) {
        $toolDir=Join-Path $testRoot ('tool-'+$arch); [void][IO.Directory]::CreateDirectory($toolDir)
        $compiler=Join-Path $toolDir 'd3dcompiler_47.dll'
        Write-FixturePe $fakeExe $arch $commands $v5
        Write-FixturePe (Join-Path $toolDir 'LatencyDiag.exe') $arch @('--gpu-level','--rings','--no-stress','--no-user-load','--no-wpr','StressLoad.exe')
        Write-FixturePe (Join-Path $toolDir 'StressLoad.exe') $arch @('--cpu','--gpu','--status-file','--frame-log')
        Write-FixturePe $compiler $arch @('D3DCompile')
        [IO.File]::WriteAllText((Join-Path $toolDir 'old.log'),'not part of package')
        $packageOutput=Join-Path $testRoot ('packaged-'+$arch)
        & (Join-Path $scriptDirectory 'Build-Package.ps1') -ExePath $fakeExe -OutputDirectory $packageOutput -ToolDirectory $toolDir -CompilerPath $compiler
        $folders=@(Get-ChildItem -LiteralPath $packageOutput | Where-Object {$_.PSIsContainer})
        Assert ($folders.Length -eq 1 -and $folders[0].Name -ceq ('Draw3Performance-v5-'+$arch)) ('short v5 directory '+$arch)
        $zips=@(Get-ChildItem -LiteralPath $packageOutput -Filter '*.zip')
        Assert ($zips.Length -eq 1 -and $zips[0].Name -cmatch ('^Draw3Performance-v5-'+$arch+'-[0-9a-f]{7}\.zip$')) ('short ZIP name '+$arch)
        $folder=$folders[0].FullName; $pack=Read-PerfJson (Join-Path $folder 'diagnostic-manifest.json')
        Test-PerfPackageManifest $pack (Join-Path $folder 'Inkeys.exe') $folder
        Assert ($pack['capture_schema'] -eq 2 -and $pack['package_revision'] -eq 5 -and $pack['capability_marker'] -ceq $v5 -and $pack['probe_revision'] -eq 3) ('v5 package and v3 resource protocol '+$arch)
        Assert ($pack['exe_architecture'] -eq $arch -and $pack['exe_sha256'] -eq (Get-PerfSha256 $fakeExe)) ('package PE and EXE SHA '+$arch)
        foreach ($name in @('diagnostic-session.json','ui3-frames.csv','ui3-batches.csv','diagnostic-events.csv')) {
            Assert ($pack['raw_schemas'][$name] -eq 1) ('v5 raw schema '+$name)
        }
        $scripts=@('Run-Draw3-Performance.cmd','Run-Draw3-Performance.ps1','Analyze-Draw3-Performance.ps1','Performance.Common.ps1','README.md','Run-Zhaoxin.cmd')
        foreach ($name in $scripts) { Assert ($pack['script_sha256'][$name] -ceq (Get-PerfSha256 (Join-Path $scriptDirectory $name))) ('package script source SHA '+$name) }
        $tools=@('LatencyDiag.exe','StressLoad.exe','d3dcompiler_47.dll')
        if ($arch -eq 'x64') { $tools+='zhaoxin-probe.exe' }
        foreach ($name in $tools) {
            $source=Join-Path $toolDir $name
            if ($name -eq 'zhaoxin-probe.exe') { $source=Join-Path $scriptDirectory '../../.trellis/tasks/12-21-draw3-zhaoxin-shape-correction-tiles/research/zhaoxin-probe/zhaoxin-probe.exe' }
            Assert ($pack['tool_sha256'][$name] -ceq (Get-PerfSha256 $source) -and (Get-PerfExeArchitecture (Join-Path $folder $name)) -ceq $arch) ('tool source SHA/architecture '+$name)
        }
        $expected=@('Inkeys.exe','diagnostic-manifest.json')+$scripts+$tools
        $archive=[IO.Compression.ZipFile]::OpenRead($zips[0].FullName)
        try {
            $names=@($archive.Entries | ForEach-Object { $_.FullName.Replace('\','/') })
            $paths=@($expected | ForEach-Object { $folders[0].Name+'/'+$_ })
            Assert ($names.Count -eq $paths.Count -and -not (Compare-Object -ReferenceObject $paths -DifferenceObject $names -CaseSensitive)) ('exact ZIP files '+$arch)
            foreach ($entry in $archive.Entries) {
                $name=[IO.Path]::GetFileName($entry.FullName); $stream=$entry.Open(); $hash=[Security.Cryptography.SHA256]::Create()
                try { $actual=[BitConverter]::ToString($hash.ComputeHash($stream)).Replace('-','').ToLowerInvariant() }
                finally { $stream.Dispose(); $hash.Dispose() }
                Assert ($actual -ceq (Get-PerfSha256 (Join-Path $folder $name))) ('ZIP stream SHA '+$name)
            }
        } finally { $archive.Dispose() }
        $wrongHash=Copy-Map $pack; $wrongHash['tool_sha256']=Copy-Map $pack['tool_sha256']; $wrongHash['tool_sha256']['StressLoad.exe']='wrong'
        $rejected=$false; try { Test-PerfPackageManifest $wrongHash $fakeExe $folder } catch { $rejected=$_.Exception.Message -like '*SHA256*StressLoad*' }
        Assert $rejected ('tool hash mismatch rejected '+$arch)
        $wrongArch='x64'; if ($arch -eq 'x64') { $wrongArch='arm64' }
        $rejected=$false; try { Test-PerfPackageTool $compiler $wrongArch (Get-PerfSha256 $compiler) } catch { $rejected=$_.Exception.Message -like '*架构*' }
        Assert $rejected ('tool architecture mismatch rejected '+$arch)
        $wrongTool=Join-Path $toolDir 'StressLoad.exe'; Write-FixturePe $wrongTool $arch @('--cpu','--gpu','--status-file')
        $rejected=$false; try { Test-PerfPackageTool $wrongTool $arch (Get-PerfSha256 $wrongTool) } catch { $rejected=$_.Exception.Message -like '*--frame-log*' }
        Assert $rejected 'outdated stress CLI rejected'
    }
    # 仅模拟旁写报告，不启动真实探针。即使 stdout 看似成功，也必须取得本次带 BOM 的原始报告。
    & {
        function Invoke-PerfOwnedWorker($Executable,$Arguments,$Directory,$TimeoutMilliseconds,$BudgetDirectory,$ByteBudget) {
            Assert ($Arguments.Count -eq 1 -and $Arguments[0] -ceq '--no-pause' -and $TimeoutMilliseconds -eq 60000) 'probe argument and deadline'
            [IO.File]::WriteAllText((Join-Path $Directory 'stdout.txt'),'stdout must not become report')
            $report=Join-Path (Split-Path -Parent $Executable) 'zhaoxin-probe-report-20261227-123456.txt'
            if ($mode -ne 'missing' -and $mode -ne 'timeout') { [IO.File]::WriteAllBytes($report,$reportBytes) }
            $code=0; $state='exited'
            if ($mode -eq 'mismatch') { $code=1 }
            if ($mode -eq 'aborted') { $code=2 }
            if ($mode -eq 'timeout') { $code=-1; $state='timeout' }
            return @{status=$state;exit_code=$code;drains_complete=$true;stopped_confirmed=$true}
        }
        $tool=Join-Path $folder 'zhaoxin-probe.exe'; $hash=Get-PerfSha256 $tool
        $cases=@{normal='completed';mismatch='failed';aborted='aborted';timeout='timeout';missing='incomplete';no_bom='incomplete';warp_only='incomplete';running='skipped';abnormal='skipped'}
        foreach ($mode in $cases.Keys) {
            $probeRoot=Join-Path $testRoot ('probe-'+$mode); [void][IO.Directory]::CreateDirectory($probeRoot)
            $body='驱动类型=WARP 总体结果：全部通过'
            if ($mode -ne 'warp_only') { $body='驱动类型=HARDWARE '+$body }
            if ($mode -eq 'mismatch') { $body='总体结果：存在失败项' }
            if ($mode -eq 'aborted') { $body='总体结果：存在中止项' }
            $reportBytes=[Text.Encoding]::UTF8.GetBytes($body)
            if ($mode -ne 'no_bom') { $reportBytes=[byte[]]([Text.Encoding]::UTF8.GetPreamble()+$reportBytes) }
            $result=Invoke-PerfZhaoxinProbe $probeRoot $tool $hash ($mode -ne 'running') ($mode -ne 'abnormal')
            $status=Read-PerfJson (Join-Path $probeRoot 'zhaoxin-status.json')
            Assert ($status['status'] -ceq $cases[$mode] -and $status.ContainsKey('exit_code') -and $status['exit_code'] -eq $result.exit_code) ('probe status '+$mode)
            $path=Join-Path $probeRoot 'zhaoxin-probe.txt'
            if ($mode -in @('running','abnormal','missing','timeout')) { Assert (-not [IO.File]::Exists($path)) ('no invented probe report '+$mode) }
            else { Assert ([BitConverter]::ToString([IO.File]::ReadAllBytes($path)) -ceq [BitConverter]::ToString($reportBytes)) ('original report preserved '+$mode) }
        }
    }
    # 测试版脚本允许现代 AST；用户脚本禁止依赖 PS3+/NET4 新接口。
    foreach ($file in @(Get-ChildItem -LiteralPath $scriptDirectory -Filter '*.ps1')) {
        $tokens=$null; $parseErrors=$null; [void][Management.Automation.Language.Parser]::ParseFile($file.FullName,[ref]$tokens,[ref]$parseErrors)
        Assert ($parseErrors.Count -eq 0) ('AST '+$file.Name)
        if ($file.Name -notmatch '^(Build-Package|Test-Draw3-Performance)') { $text=[IO.File]::ReadAllText($file.FullName); Assert ($text -notmatch '\$PSScriptRoot|\[ordered\]|\[pscustomobject\]|::new\(|Convert(To|From)-Json|Get-CimInstance|Get-FileHash| -sh[l|r] |\.Restart\(') ('PS2 forbidden API '+$file.Name) }
    }
    Write-PerfJson (Join-Path $testRoot 'test-results.json') @{status='passed';assertions=$passes;count=$passes.Count;ps_version=[string]$PSVersionTable.PSVersion;scope='离线合成数值/无 GUI mock 进程；未实测 Win7 PS2、RTS、D3D、SuperTop 或目标硬件'}
    Write-Host ('PASS '+$passes.Count+' 项；结果: '+$testRoot)
    exit 0
} catch {
    Write-PerfJson (Join-Path $testRoot 'test-results.json') @{status='failed';assertions=$passes;count=$passes.Count;error=$_.Exception.ToString();ps_version=[string]$PSVersionTable.PSVersion}
    Write-Host ('FAIL: '+$_.Exception.Message+'；结果: '+$testRoot)
    exit 1
}
