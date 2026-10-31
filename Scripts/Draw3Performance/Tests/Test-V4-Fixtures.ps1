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
