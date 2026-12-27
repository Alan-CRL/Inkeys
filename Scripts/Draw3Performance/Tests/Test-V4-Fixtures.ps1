# 包4：完整生命周期才能区分未出队与出队后拒绝，复用 record 必须按 generation 精确关联。
$lifecycleColumns=('record_id,generation,sequence,tablet_context_id,contact_id,source_qpc,down_admission_revision,current_admission_revision,dequeue_qpc,decision_qpc,gate_flags,workspace,disposition,reason,related_record_id,related_generation' -split ',')
$admissionColumns=('event_id,qpc,source,requested_blocked,old_revision,new_revision,base_blocked,shortcut_blocked,consumer_fatal' -split ',')
function Lifecycle-Capture([string]$Name,[string]$Behavior='valid') {
    $inputs=@((Input 1 0 $baseFrames[0]),(Input 2 0 $baseFrames[1]),(Input 3 0 $baseFrames[3]))
    for ($i=0;$i -lt $inputs.Length;$i++) {$inputs[$i].generation=$i+1;$inputs[$i].admission_revision=4;$inputs[$i].invalidation_reason=0}
    foreach ($i in @(0,2)) {foreach ($field in @('consume_qpc','process_end_qpc','adopt_qpc','raster_qpc','stored_qpc','present_return_qpc','proof_valid','proof_supported')) {$inputs[$i][$field]=0};$inputs[$i].outcome='published_not_consumed'}
    $inputs[0].admission_revision=2
    $root=Capture $Name $baseFrames $inputs
    $hostPath=Join-Path $root 'host-0001'
    $session=Read-PerfJson (Join-Path $hostPath 'session.json')
    $session['raw_schemas']=@{'input-events.csv'=2;'input-lifecycle.csv'=1;'admission-events.csv'=1}
    $session['lifecycle_seen']=2;$session['lifecycle_retained']=2;$session['lifecycle_dropped']=0;$session['lifecycle_capacity']=4096
    $session['admission_seen']=2;$session['admission_retained']=2;$session['admission_dropped']=0;$session['admission_capacity']=1024
    $rows=@()
    for ($i=0;$i -lt 2;$i++) {
        $input=$inputs[$i];$row=@{};foreach ($field in $lifecycleColumns) {$row[$field]=0}
        foreach ($field in @('record_id','generation','sequence','tablet_context_id','contact_id','source_qpc')) {$row[$field]=$input[$field]}
        $row.down_admission_revision=$input.admission_revision;$row.current_admission_revision=4;$row.dequeue_qpc=$input.published_qpc+1;$row.decision_qpc=$row.dequeue_qpc+1;$row.disposition='accepted';$row.reason='accepted'
        if ($i -eq 0) {$row.current_admission_revision=3;$row.gate_flags=1;$row.disposition='rejected';$row.reason='admission_blocked'}
        $rows+=$row
    }
    $gates=@(@{event_id=1;qpc=80;source='shortcut';requested_blocked=1;old_revision=2;new_revision=3;base_blocked=0;shortcut_blocked=1;consumer_fatal=0},@{event_id=2;qpc=110;source='shortcut';requested_blocked=0;old_revision=3;new_revision=4;base_blocked=0;shortcut_blocked=0;consumer_fatal=0})
    switch ($Behavior) {
        'dropped' {$session['lifecycle_seen']=3;$session['lifecycle_dropped']=1}
        'missing_gate' {$gates=@($gates[0])}
        'duplicate' {$rows[1]=Copy-Map $rows[0]}
        'generation_mismatch' {$rows[0].generation=99}
        'init_failure' {$rows[0].reason='model_down_failed'}
    }
    $session['receipts_seen']=1;$session['receipts_retained']=1
    $completion=Read-PerfJson (Join-Path $root 'completion.json')
    foreach ($field in @('lifecycle_seen','lifecycle_retained','lifecycle_dropped','admission_seen','admission_retained','admission_dropped','receipts_seen','receipts_retained')) {$completion['export_status'][$field]=$session[$field]}
    Write-PerfJson (Join-Path $root 'completion.json') $completion
    Write-PerfJson (Join-Path $hostPath 'session.json') $session
    $v4InputColumns=$inputColumns+@('invalidation_reason');if ($Behavior -eq 'missing_invalidation') {$v4InputColumns=$inputColumns}
    Write-Csv (Join-Path $hostPath 'input-events.csv') $v4InputColumns $inputs
    Write-Csv (Join-Path $hostPath 'input-lifecycle.csv') $lifecycleColumns $rows
    Write-Csv (Join-Path $hostPath 'admission-events.csv') $admissionColumns $gates
    return $root
}
$root=Lifecycle-Capture 'v4-lifecycle-valid';$v4=Analyze $root;$life=$v4['input_lifecycle']
Assert ($v4['status'] -eq 'complete' -and $life['dequeued'] -eq 2 -and $life['published_down_with_lifecycle'] -eq 2 -and $life['not_dequeued_with_complete_lifecycle'] -eq 1) 'v4 actual dequeue distinct from initialized consumption'
Assert ($life['reasons']['admission_blocked'] -eq 1 -and $life['dispositions']['accepted'] -eq 1 -and $life['gate_sources']['shortcut'] -eq 2) 'v4 gate rejection and shortcut transitions retained'
$root=Lifecycle-Capture 'v4-lifecycle-dropped' 'dropped';$v4=Analyze $root
Assert ($v4['status'] -eq 'incomplete' -and $v4['input_lifecycle']['not_dequeued_with_complete_lifecycle'] -eq 0) 'v4 lifecycle capacity drop never proves no dequeue'
$root=Lifecycle-Capture 'v4-missing-gate' 'missing_gate';$v4=Analyze $root
Assert ($v4['status'] -eq 'incomplete') 'v4 missing gate rows invalidate completeness'
$root=Lifecycle-Capture 'v4-duplicate-lifecycle' 'duplicate';$v4=Analyze $root
Assert ($v4['status'] -eq 'incomplete') 'v4 duplicate lifecycle identity refused'
$root=Lifecycle-Capture 'v4-generation-mismatch' 'generation_mismatch';$v4=Analyze $root
Assert ($v4['input_lifecycle']['published_down_with_lifecycle'] -eq 1) 'v4 old generation cannot attach to reused record'
$root=Lifecycle-Capture 'v4-init-failed' 'init_failure';$v4=Analyze $root
Assert ($v4['input_lifecycle']['reasons']['model_down_failed'] -eq 1) 'v4 initialization failure reason retained'

$root=Lifecycle-Capture 'v4-missing-invalidation' 'missing_invalidation';$v4=Analyze $root
Assert ($v4['status'] -eq 'incomplete' -and $v4['input_lifecycle']['not_dequeued_with_complete_lifecycle'] -eq 0) 'v4 schema2 requires invalidation reason column'

# 由主测试在载入 Joint-Capture 后调用，只替换 Draw3 夹具，不重复构造联合诊断文件。
function Test-V5Draw3Input {
    $legacy=Lifecycle-Capture 'v4-input-unsupported-v5-enums'
    $legacyRows=@($baseFrames | ForEach-Object {Copy-Map $_}); $legacyRows[3].present_mode=2
    Write-Csv (Join-Path $legacy 'host-0001/frames.csv') $frameColumns $legacyRows
    $legacyInput=Join-Path $legacy 'host-0001/input-events.csv'
    $legacyRows=@(Import-Csv $legacyInput | ForEach-Object { $r=@{}; foreach ($p in $_.PSObject.Properties) { $r[$p.Name]=$p.Value }; $r })
    $legacyRows[1].effective_tool=9; Write-Csv $legacyInput ($inputColumns+@('invalidation_reason')) $legacyRows
    $old=Analyze $legacy
    Assert ($old['status'] -eq 'incomplete' -and $old['totals']['frames_invalid'] -eq 1 -and $old['totals']['input_invalid'] -eq 1) 'v4 keeps its previous mode and tool range'
    foreach ($case in @('pointer_mouse','mixed','missing_rts','wrong_phase','wrong_contact','missing_init','invalid_init','dropped_init','conflict','invalid_mode','invalid_tool','invalid_mask')) {
        $root=Joint-Capture ('v5-input-'+$case)
        $hostPath=Join-Path $root 'host-0001'
        $session=Read-PerfJson (Join-Path $hostPath 'session.json')
        $completion=Read-PerfJson (Join-Path $root 'completion.json')
        $init=Read-PerfJson (Join-Path $hostPath 'initialization.json')
        $session['package_revision']=5
        $session['raw_schemas']=@{'input-events.csv'=2;'input-lifecycle.csv'=1;'admission-events.csv'=1}
        $frames=@($baseFrames | ForEach-Object {Copy-Map $_})
        $frames[0].present_mode=2; $frames[1].present_mode=3; $frames[2].present_mode=4
        $frames[2].tool_mask=512; $frames[3].tool_mask=24 # Shape 单独计入，橡皮和激光不计。
        $events=@($init['events'])
        $events+=@{stage='input_ready_pointer';start_qpc=90;end_qpc=104;hresult=0;succeeded=$true}
        $events+=@{stage='input_ready_rts_basic_xy';start_qpc=950;end_qpc=970;hresult=0;succeeded=$true}
        $events+=@{stage='input_ready_win32_mouse';start_qpc=1010;end_qpc=1015;hresult=0;succeeded=$true}
        $callback=Input 1 0 $frames[2]; $callback.generation=3; $callback.admission_revision=2
        $callback.device_type=2; $callback.tablet_context_id=19; $callback.contact_id=3; $callback.effective_tool=9; $callback.invalidation_reason=0
        $callbacks=@($callback); $rows=@()
        for ($i=0; $i -lt 4; $i++) {
            $row=@{}; foreach ($field in $lifecycleColumns) { $row[$field]=0 }
            $row.record_id=1; $row.generation=$i+1; $row.sequence=2; $row.contact_id=$i+1
            $row.tablet_context_id=@(17,4294967294,19,4294967294)[$i]
            $row.source_qpc=$frames[$i].start_qpc+1; $row.dequeue_qpc=$row.source_qpc+2; $row.decision_qpc=$row.dequeue_qpc+1
            $row.down_admission_revision=2; $row.current_admission_revision=2; $row.disposition='accepted'; $row.reason='accepted'
            $rows+=$row
        }
        switch ($case) {
            'pointer_mouse' { $callbacks=@(); $events[2].stage='input_ready_pointer' }
            'missing_rts' { $callbacks=@(); $events[2].stage='input_ready_rts_extended' }
            'wrong_phase' { $callback.phase=1 }
            'wrong_contact' { $callback.contact_id=13 }
            'missing_init' { $events=@($events[0]); $callbacks=@() }
            'invalid_init' { $events[1].succeeded=$false }
            'conflict' { $events[2].stage='input_ready_pointer' }
            'invalid_mode' { $frames[1].present_mode=5 }
            'invalid_tool' { $callback.effective_tool=10 }
            'invalid_mask' { $frames[0].prior_tool_mask=1024 }
        }
        $init['events']=$events; $init['events_seen']=$events.Count; $init['events_dropped']=0
        if ($case -eq 'dropped_init') { $init['events_seen']=$events.Count+1; $init['events_dropped']=1 }
        $gate=@{event_id=1;qpc=10;source='initial';requested_blocked=0;old_revision=2;new_revision=2;base_blocked=0;shortcut_blocked=0;consumer_fatal=0}
        $session['lifecycle_capacity']=4096; $session['admission_capacity']=1024
        $counts=@{inputs=$callbacks.Count;lifecycle=$rows.Count;receipts=$rows.Count;admission=1}
        foreach ($kind in $counts.Keys) {
            foreach ($suffix in @('_seen','_retained','_dropped')) {
                $n=$counts[$kind]; if ($suffix -eq '_dropped') { $n=0 }
                $session[$kind+$suffix]=$n; $completion['export_status'][$kind+$suffix]=$n
            }
        }
        Write-PerfJson (Join-Path $hostPath 'session.json') $session
        Write-PerfJson (Join-Path $hostPath 'initialization.json') $init
        Write-PerfJson (Join-Path $root 'completion.json') $completion
        Write-Csv (Join-Path $hostPath 'frames.csv') $frameColumns $frames
        Write-Csv (Join-Path $hostPath 'input-events.csv') ($inputColumns+@('invalidation_reason')) $callbacks
        Write-Csv (Join-Path $hostPath 'input-lifecycle.csv') $lifecycleColumns $rows
        Write-Csv (Join-Path $hostPath 'admission-events.csv') $admissionColumns @($gate)
        $result=Analyze $root; $life=$result['input_lifecycle']; $down=$result['input_phases']['Down']
        if ($case -eq 'pointer_mouse') {
            Assert ($result['status'] -eq 'complete' -and $life['dequeued'] -eq 4 -and $life['dequeued_by_backend']['pointer'] -eq 3 -and $life['dequeued_by_backend']['win32_mouse'] -eq 1) 'v5 Pointer and Win32 mouse have lifecycle without RTS'
            Assert ($down['callbacks'] -eq 0 -and $down['software_latency_reason'] -like '*不适用*' -and $result['distributions']['input_Down_callback_present']['count'] -eq 0) 'v5 non-RTS latency is inapplicable'
        } elseif ($case -eq 'mixed') {
            Assert ($result['status'] -eq 'complete' -and $life['published_down_with_lifecycle'] -eq 1 -and $life['dequeued_by_backend']['rts_basic_xy'] -eq 1 -and $down['confirmed'] -eq 1) 'v5 mixed host keeps exact RTS mouse proof'
            Assert ($result['totals']['frames_valid'] -eq 4 -and $result['analysis_limits']['tool_phase_groups'] -eq 44 -and $result['input_tool_phases']['Shape:Down']['confirmed'] -eq 1 -and $result['gpu_coverage']['ink_draw_frames'] -eq 1) 'v5 present modes 2-4, Shape and ink mask'
        } else {
            $expected=@{missing_rts='没有对应已发布Down';wrong_phase='没有对应已发布Down';wrong_contact='接触身份不符';missing_init='没有对应已发布Down';
                invalid_init='输入后端就绪记录无效';dropped_init='输入初始化记录不完整';conflict='后端或接触身份不符';
                invalid_mode='present mode/target';invalid_tool='effective_tool';invalid_mask='DrawingTool'}
            Assert ($result['status'] -eq 'incomplete' -and ($result['issues'] -join ' ').Contains($expected[$case])) ('v5 reject missing or conflicting input evidence or unknown enum '+$case)
        }
    }
}
