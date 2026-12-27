# 包 5 使用同一套合成 Host 和最终进程身份。这里仅写离线证据，不启动探针或产品。
function Joint-Capture([string]$Name,[string]$Behavior='valid') {
    $root=Capture $Name
    $launch=Read-PerfJson (Join-Path $root 'launch.json')
    $finish=Read-PerfJson (Join-Path $root 'completion.json')
    $finish['normal_shutdown']=$true; $finish['timeline_exported']=$true; $finish['timeline_dropped']=$false; $finish['samples_dropped']=$false
    if ($Behavior -eq 'no_completion_flag') { [void]$finish.Remove('timeline_exported') }
    $logName='2026-12-27T12-00-00_1.log'; $finish['log_file']=Join-Path $root $logName
    Write-PerfJson (Join-Path $root 'completion.json') $finish
    $logDir=Join-Path $root 'ordinary-logs'; [void][IO.Directory]::CreateDirectory($logDir)
    $file=Join-Path $logDir ('00-'+$logName)
    if ($Behavior -ne 'no_owner_log') { [IO.File]::WriteAllText($file,'test') }
    $size=4; if ($Behavior -eq 'log_truncated') { $size=5 }
    Write-PerfJson (Join-Path $root 'ordinary-log-index.json') @{files=@(@{name=$logName;bytes=$size;status='copied_final_owner'})}
    $initFile=Join-Path $root 'host-0001/initialization.json'; $initRecord=Read-PerfJson $initFile
    $initRecord['events_seen']=1; $initRecord['events_dropped']=0
    if ($Behavior -eq 'init_dropped') { $initRecord['events_seen']=2; $initRecord['events_dropped']=1 }
    Write-PerfJson $initFile $initRecord
    $metadata=@{schema_version=1;session_id=$Name;pid=$launch['final_pid'];qpc_frequency=1000;clock_uncertainty_qpc=1;ui_fps=60;ui_available=$true;
        callbacks_seen=6;callbacks_retained=6;callbacks_dropped=0;batches_seen=5;batches_retained=5;batches_dropped=0;
        events_seen=12;events_retained=12;events_dropped=0;invalid_callbacks=0;invalid_batches=0;invalid_commits=0;unverified_commits=0}
    $collector=@{session_id=$Name;exe_path=$launch['exe_path'];package_revision=5;zhaoxin_probe=$false}
    if ($Behavior -eq 'host_only') {
        $path=Join-Path $root 'host-0001/session.json'; $session=Read-PerfJson $path; $session['package_revision']=5
        Write-PerfJson $path $session
    }
    $columns='batch,serial,client,epoch,segment,backend,result,valid,start_qpc,end_qpc,previous_qpc,commit_status,commit_qpc,previous_commit_qpc,attempted,committed,failed,deferred,animated,folded,fold_active,bar_width,bar_opacity,raw_dt_ms,used_dt_ms,present_lock_ms,draw_ms,get_dc_ms,ulw_ms,release_dc_ms,end_draw_ms,wake_ms,display_ms,layout_ms,animation_ms,lighting_ms,dirty_ms,resources_ms,light_slices,light_misses,light_creates,light_failures' -split ','
    $frames=@(); $batches=@()
    foreach ($serial in 1..6) {
        $row=@{}; foreach ($column in $columns) { $row[$column]=0 }
        $row.serial=$serial; $row.batch=[Math]::Max(1,$serial-1); $row.client='Bar'; $row.backend='warp'; $row.valid=1; $row.epoch=1
        $row.start_qpc=@(110,150,1000,1020,1080,1150)[$serial-1]; $row.end_qpc=$row.start_qpc+10
        $row.segment=1; $row.attempted=1; $row.committed=1; $row.commit_status=2; $row.commit_qpc=$row.start_qpc+8
        $row.bar_width=100; $row.bar_opacity='0.8'; $row.draw_ms=2
        if ($serial -eq 2) {
            $row.client='Settings'; $row.backend='hardware'; $row.commit_status=0; $row.commit_qpc=0
            $row.attempted=0; $row.committed=0; $row.bar_width=0; $row.bar_opacity=0
        } elseif ($serial -ge 3) {
            $row.segment=2; $row.folded=1; $row.fold_active=1; $row.animated=1; $row.result=1
            $row.previous_qpc=@(0,1000,1020,1080)[$serial-3]; $row.previous_commit_qpc=@(0,1008,1008,1139)[$serial-3]
            $row.raw_dt_ms=@(890,20,60,70)[$serial-3]; $row.used_dt_ms=@(0,20,50,50)[$serial-3]
            if ($serial -eq 4) { $row.deferred=1; $row.committed=0; $row.attempted=0; $row.commit_status=0; $row.commit_qpc=0; $row.result=2 }
            if ($serial -eq 5) { $row.ulw_ms=53; $row.commit_qpc=1139; $row.end_qpc=1140; $row.light_slices=4; $row.bar_width=25 }
            if ($serial -eq 6) { $row.result=0; $row.fold_active=0 }
        }
        $frames+=$row
        if ($serial -ne 2) { $batches+=@{batch=$row.batch;start_qpc=$row.start_qpc;end_qpc=$row.end_qpc;valid=1;work=1;executed=1;device_lost=0;recovery=0;target_fps=60} }
    }
    $batches[0].end_qpc=160; $batches[0].work=65; $batches[0].executed=65
    $events=@('id,qpc,event,related,tool,workspace,tile_x,tile_y,items',
        '1,980,stroke,0,1,1,0,0,0','2,990,fold_draw,1,1,1,0,0,0','3,1000,stroke,0,3,0,0,0,0','4,1001,fold_skip,3,0,0,0,0,0',
        '5,1040,correction_begin,0,0,0,0,0,3','6,1044,tile_pool,5,0,0,-12,7,2','7,1046,tile_single,5,0,0,-11,7,1',
        '8,1050,correction_applied,5,0,0,0,0,0','9,1051,tile_fallback,0,0,0,0,1,3','10,1052,correction_begin,0,0,0,0,0,1',
        '11,1055,tile_replay,10,0,0,0,1,4','12,1060,correction_deferred,10,0,0,0,0,0')
    switch ($Behavior) {
        'drops' { $metadata.callbacks_seen=7; $metadata.callbacks_dropped=1; $metadata.events_seen=13; $metadata.events_dropped=1 }
        'bad_previous' { $frames[2].previous_qpc=110 }
        'bad_fps' { $batches[2].target_fps=0 }
        'switch_fps' { $batches[2].target_fps=30 }
        'ending' { $frames[5].fold_active=1 }
        'manual' { $events[2]='2,990,fold_skip,1,1,1,0,0,0' }
        'bad_batch' { $batches[0].executed=1 }
        'bad_pid' { $metadata.pid++ }
        'bad_frequency' { $metadata.qpc_frequency=2000 }
        'calibration' { $metadata.clock_uncertainty_qpc=18 }
        'bad_accounting' { $metadata.events_seen=11 }
        'unavailable' { $metadata.ui_available=$false }
        'bad_type' { $metadata.events_seen='12' }
        'bad_commit' { $frames[2].commit_qpc=1011 }
        'unverified' { $frames[2].commit_status=1; $frames[2].commit_qpc=0; $frames[3].previous_commit_qpc=0; $frames[4].previous_commit_qpc=0 }
        'bad_stage' { $frames[4].draw_ms='NaN' }
        'bad_related' { $events[8]='8,1050,correction_applied,3,0,0,0,0,0' }
        'late_tile' { $events[9]='9,1051,tile_fallback,5,0,0,0,1,3' }
        'failed' { $events[8]='8,1050,correction_failed,5,0,0,0,0,0' }
        'bad_count' { $metadata.batches_seen=6; $metadata.batches_retained=6 }
        'bad_probe' { $collector.zhaoxin_probe=$true }
        'no_trigger' { $events[2]='2,990,fold_skip,1,0,0,0,0,0'; foreach ($f in $frames) { $f.fold_active=0; $f.folded=0 } }
        'erasing' { $events[1]='1,980,stroke,0,3,1,0,0,0'; $events[2]='2,990,fold_erase,1,3,1,0,0,0' }
    }
    if (@('probe','mismatch','warp_only','no_adapter') -contains $Behavior) {
        $collector.zhaoxin_probe=$true
        $status=@{status='completed';exit_code=0}; $lines=@('Inkeys 兆芯暂存池探针 v1')
        foreach ($backend in @('HARDWARE','WARP')) {
            if ($backend -eq 'HARDWARE') { if ($Behavior -eq 'warp_only') { continue }; $lines+='==== 硬件适配器 #0 ====' }
            else { $lines+='==== WARP（软件对照） ====' }
            $lines+=@('  适配器：Synthetic','  VendorId=0x1234 DeviceId=0x5678',('  驱动类型='+$backend+' 特性级别=11_0'))
            if ($Behavior -eq 'no_adapter' -and $backend -eq 'HARDWARE') { $lines[$lines.Length-2]='' }
            foreach ($case in @('A1','A2','B0','B1','B2','C1','D1','D2')) {
                if ($Behavior -eq 'mismatch' -and $case -eq 'D1' -and $backend -eq 'HARDWARE') { $lines+='  [失败] D1 整组合成'; $status.status='failed'; $status.exit_code=1 }
                else { $lines+=('  [通过] '+$case+' 离屏测试') }
            }
        }
        if ($status.exit_code) { $lines+='总体结果：存在失败项' } else { $lines+='总体结果：全部通过' }
        Write-PerfJson (Join-Path $root 'zhaoxin-status.json') $status
        [IO.File]::WriteAllLines((Join-Path $root 'zhaoxin-probe.txt'),[string[]]$lines,(New-Object Text.UTF8Encoding($true)))
    }
    if (@('host_only','file_only') -notcontains $Behavior) { Write-PerfJson (Join-Path $root 'collector-session.json') $collector }
    if (@('host_only','collector_only') -notcontains $Behavior) { Write-PerfJson (Join-Path $root 'diagnostic-session.json') $metadata }
    if ($Behavior -ne 'no_events') { [IO.File]::WriteAllLines((Join-Path $root 'diagnostic-events.csv'),[string[]]$events,(New-Object Text.UTF8Encoding($true))) }
    Write-Csv (Join-Path $root 'ui3-batches.csv') ('batch,start_qpc,end_qpc,valid,work,executed,device_lost,recovery,target_fps' -split ',') $batches
    if ($Behavior -ne 'no_frames') { Write-Csv (Join-Path $root 'ui3-frames.csv') $columns $frames }
    return $root
}

$root=Joint-Capture 'v5-valid'; $v5=Analyze $root; $joint=$v5['joint_diagnostics']; $fold=$joint['fold']; $times=$fold['times']
Assert ($v5['status'] -eq 'complete' -and $joint['coverage'] -eq 'complete' -and $v5['analyzer_revision'] -eq 5) 'v5 valid combined capture'
Assert ($fold['requests'] -eq 1 -and $fold['matched'] -eq 1 -and $times['stroke_to_request_ms']['max_ms'] -eq 10 -and $times['request_to_commit_ms']['max_ms'] -eq 18 -and $times['stroke_to_commit_ms']['max_ms'] -eq 28) 'v5 accepted stroke -> request -> true commit, not callback end'
Assert ($fold['active_frames'] -eq 3 -and $times['active_interval_ms']['count'] -eq 2 -and $times['active_interval_ms']['max_ms'] -eq 60 -and $times['raw_dt_ms']['max_ms'] -eq 60 -and $times['used_dt_ms']['max_ms'] -eq 50) 'v5 exclude idle wake, non-animation tail and clamped dt'
Assert ($times['commit_interval_ms']['max_ms'] -eq 131 -and $fold['deferred'] -eq 1 -and $fold['commits'] -eq 2 -and $fold['long_intervals'] -eq 1) 'v5 retry does not fabricate commit or sever true prior commit'
Assert ($fold['slow_with_draw'] -eq 1 -and $fold['slow_with_long_work'] -eq 1 -and $times['ulw_ms']['max_ms'] -eq 53 -and $joint['ui3']['clients']['Settings']['hardware'] -eq 1) 'v5 slow active interval matches Draw3 work and measured UI stage'
Assert ($fold['trigger_frames'] -eq 3 -and $fold['trigger_slow'] -eq 1) 'v5 only associates contiguous frames with the observed request'
Assert ($fold['requests_with_draw'] -eq 1 -and $times['between_callbacks_ms']['max_ms'] -eq 50 -and $joint['correction']['applied_with_pool'] -eq 1) 'v5 request window and between-callback evidence are separate'
Assert ($joint['correction']['applied_with_multi_tiles'] -eq 1 -and $joint['correction']['linked_multi_tiles'] -eq 1 -and $joint['correction']['max_slice'] -eq 4 -and $joint['correction']['max_contributors'] -eq 3 -and $joint['correction']['applied_elapsed']['max_ms'] -eq 10) 'v5 correction identity, unlinked tiles and replay ordinal distinct'
$report=[IO.File]::ReadAllText((Join-Path $root 'report.md'))
Assert ($report.Contains('首次真实收起提交') -and $report.Contains('host-0001 #4') -and $report.Contains('(-12, 7)') -and $report.Contains('未选择或未采集独立探针')) 'v5 Chinese report carries timed, signed tile and optional evidence'
foreach ($behavior in @('file_only','no_trigger','erasing','probe','ending','manual','switch_fps')) {
    $v5=Analyze (Joint-Capture ('v5-'+$behavior) $behavior); $joint=$v5['joint_diagnostics']
    Assert ($v5['status'] -eq 'complete' -and $joint['coverage'] -eq 'complete') ('v5 '+$behavior)
    if ($behavior -eq 'no_trigger') { Assert ($joint['fold']['requests'] -eq 0 -and $null -eq $joint['fold']['times']['stroke_to_commit_ms']['max_ms']) 'v5 no automatic collapse keeps unknown latency' }
    if ($behavior -eq 'erasing') { Assert ($joint['events']['counts']['fold_erase'] -eq 1 -and $joint['fold']['matched'] -eq 1) 'v5 eraser triggers independently' }
    if ($behavior -eq 'switch_fps') { Assert ($joint['fold']['over_budget'] -eq 1 -and $joint['batches_at_30_fps'] -eq 1 -and $null -eq $joint['budget_ms']) 'v5 uses each batch deadline after fps change' }
    if ($behavior -eq 'ending') { Assert ($joint['fold']['active_frames'] -eq 4 -and $joint['fold']['times']['active_interval_ms']['max_ms'] -eq 70) 'v5 final advancement frame remains eligible' }
    if ($behavior -eq 'manual') { Assert ($joint['fold']['active_frames'] -eq 3 -and $joint['fold']['trigger_frames'] -eq 0) 'v5 manual animations have no stroke attribution' }
    if ($behavior -eq 'probe') { Assert ($joint['zhaoxin']['verified'] -and $joint['zhaoxin']['devices'].Count -eq 2) 'v5 independent HW and WARP results' }
}
foreach ($behavior in @('no_completion_flag','no_owner_log','log_truncated','init_dropped','no_adapter','bad_fps','drops','bad_previous','bad_batch','bad_pid','bad_frequency','calibration','bad_accounting','unavailable','bad_type','bad_commit','unverified','bad_stage','bad_related','late_tile','failed','bad_count','collector_only','host_only','no_events','no_frames','bad_probe','mismatch','warp_only')) {
    $v5=Analyze (Joint-Capture ('v5-'+$behavior) $behavior); $joint=$v5['joint_diagnostics']
    Assert ($v5['status'] -eq 'incomplete' -and $joint['coverage'] -ne 'complete' -and $v5['issues'].Count -gt 0) ('v5 rejects '+$behavior)
    if ($behavior -eq 'unverified') { Assert ($joint['fold']['matched'] -eq 0) 'v5 unverified stamp cannot borrow later true commit' }
    if ($behavior -eq 'calibration') { Assert ($joint['fold']['ambiguous'] -eq 1 -and $joint['fold']['matched'] -eq 0) 'v5 calibration uncertainty does not prove first commit timing' }
    if ($behavior -eq 'failed') { Assert ($joint['correction']['applied_with_multi_tiles'] -eq 0) 'v5 failure never proves correction applied' }
    if ($behavior -eq 'mismatch') { Assert ($joint['zhaoxin']['devices'][0]['cases']['D1'] -eq '失败' -and $joint['zhaoxin']['devices'][1]['cases']['D1'] -eq '通过') 'v5 probe separates failed hardware case from WARP' }
}
$old=Analyze (Capture 'v5-analyzer-legacy')
Assert ($old['status'] -eq 'complete' -and $old['joint_diagnostics']['coverage'] -eq 'not_collected') 'v5 legacy capture has no implicit UI measurement'
