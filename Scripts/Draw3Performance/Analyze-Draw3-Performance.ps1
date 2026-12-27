param([Parameter(Mandatory=$true)][string]$CaptureRoot)
$ErrorActionPreference='Stop'
$scriptDirectory=Split-Path -Parent $MyInvocation.MyCommand.Path
. (Join-Path $scriptDirectory 'Performance.Common.ps1')
$CaptureRoot=[IO.Path]::GetFullPath($CaptureRoot).TrimEnd('\')
$issues=New-Object Collections.ArrayList
$metrics=@{}; $frameIndex=@{}; $longFrames=New-Object Collections.ArrayList
$hosts=New-Object Collections.ArrayList; $phases=@{}; $toolPhases=@{}; $gpuStatuses=@{}
$totals=@{validation_issues=0L;frames_seen=0L;frames_retained=0L;frames_dropped=0L;inputs_seen=0L;inputs_retained=0L;inputs_dropped=0L;receipts_seen=0L;receipts_retained=0L;receipts_dropped=0L;proof_overflow=0L;invalid_intervals=0L;frames_csv_rows=0L;frames_valid=0L;frames_invalid=0L;input_csv_rows=0L;input_valid=0L;input_invalid=0L;present_attempted=0L;present_api_attempted=0L;present_success=0L;present_failure=0L;present_non_s_ok_status=0L;present_preparation_failure=0L;present_noop=0L;active_intervals=0L;idle_boundaries=0L;gpu_rows=0L;gpu_invalid=0L;analysis_truncated=0L}
$stageNames=@('control','ingress','model_reset','model_update','model_predict','geometry','snapshot','composite','upload_map','upload_copy','draw_submit','present','ulw_copy_submit','ulw_map','ulw_rows','ulw_update','deadline_wait','idle_wait')
$priorNames=@('ingress','model_reset','model_update','model_predict','upload_map','upload_copy','draw_submit')
$toolNames=@('Pen','HardPen','Highlighter','Eraser','Laser','SolidLine','DashedLine','OutlineRectangle','FilledRectangle')
$totals.gpu_non_render_candidates=0L; $totals.gpu_unmatched=0L
$captureSchema=1; $renderGroups=@{}; $graphicsTop=New-Object Collections.ArrayList
$graphics=@{coverage='not_collected_by_v1';calls_seen=0L;calls_retained=0L;calls_dropped=0L;slow_calls_seen=0L;slow_calls_retained=0L;slow_calls_dropped=0L;resources_seen=0L;resources_retained=0L;resources_dropped=0L;unique_detail_calls=0L;invalid_detail_calls=0L;group_calls_dropped=0L;site_collisions=0L;groups=(New-Object Collections.ArrayList);hosts=@{}}
$inputLifecycle=@{coverage='not_collected';hosts=@{};dequeued=0L;dequeued_by_backend=@{};published_down_with_lifecycle=0L;published_down_without_lifecycle_evidence=0L;not_dequeued_with_complete_lifecycle=0L;dispositions=@{};reasons=@{};gate_sources=@{};invalidation_reasons=@{};lifecycle_seen=0L;lifecycle_retained=0L;lifecycle_dropped=0L;admission_seen=0L;admission_retained=0L;admission_dropped=0L}
$gpuCoverage=@{draw_frames=0L;ready_draw_samples=0L;ready_draw_frames=0L;empty_work_samples=0L;missing_marker_samples=0L;clipped_marker_samples=0L;unmatched_samples=0L;longest_covered_frame_work_ms=$null;primary_draw_frames=0L;selection_draw_frames=0L;ink_draw_frames=0L;legacy_inferred_samples=0L;geometry_samples=0L;composite_samples=0L;readback_samples=0L;stage_without_work=0L;prior_samples=0L;ready_prior_draw_segments=0L}
$graphicsRoles=@('unknown','ink_data','global_constants','highlighter_data','laser_data','composite_vertices','layer_texture','back_buffer','staging_readback','snapshot_texture','other');$graphicsPasses=@('unknown','initialization','geometry','snapshot','composite','present','recovery');$graphicsAttributions=@('frame','prior','split_prior_frame','cross_frame','unassigned')
$coveredGpuFrames=@{}; $graphicsOperations=@('map','write_copy','write_constant','unmap','bind','copy','clear','draw','present','other')
$rowBudget=262144; $frameBudget=65536; $metricBudget=262144; $hostBudget=16

function Add-Issue([string]$Message) { $totals.validation_issues++; if ($issues.Count -lt 256) { [void]$issues.Add($Message) } }
function Number($Row,[string]$Name,[bool]$Optional=$false) {
    $value=0L
    if ($Optional -and [string]$Row[$Name] -eq '') { return $null }
    if (-not [long]::TryParse([string]$Row[$Name],[Globalization.NumberStyles]::Integer,[Globalization.CultureInfo]::InvariantCulture,[ref]$value) -or $value -lt 0) { throw "数值非法: $Name" }
    return $value
}
function Flag($Row,[string]$Name) { $n=Number $Row $Name; if ($n -gt 1) { throw "布尔非法: $Name" }; return ($n -eq 1) }
function Signed($Row,[string]$Name) {
    $n=0L; if (-not [long]::TryParse([string]$Row[$Name],[ref]$n)) { throw "有符号数非法: $Name" }; return $n
}
function Add-Metric([string]$Name,[double]$Value) {
    if ([double]::IsNaN($Value) -or [double]::IsInfinity($Value) -or $Value -lt 0) { throw "非有限指标: $Name" }
    if (-not $metrics.ContainsKey($Name)) { $metrics[$Name]=New-Object 'Collections.Generic.List[double]' }
    if ($metrics[$Name].Count -ge $metricBudget) { $totals.analysis_truncated++; return }
    $metrics[$Name].Add($Value)
}
function Add-Delta($Row,[string]$Start,[string]$End,[string]$Name,[double]$Frequency) {
    $a=Number $Row $Start; $b=Number $Row $End
    if ($a -eq 0 -or $b -eq 0) { return $false }
    # 跨线程负一 tick 也不伪装成零；纳入非法/量化不确定计数。
    if ($b -lt $a) { throw "时间逆序或量化不确定: $Start -> $End" }
    Add-Metric $Name (([double]($b-$a))*1000.0/$Frequency)
    return $true
}
function Count-Key($Map,[string]$Key) { if (-not $Map.ContainsKey($Key)) { $Map[$Key]=0L }; $Map[$Key]++ }
function Csv-Rows([string]$Path,[string[]]$Required,[scriptblock]$Action,[int]$Budget) {
    if (-not [IO.File]::Exists($Path)) { Add-Issue ('缺少 CSV: ' + $Path); return 0L }
    if ((New-Object IO.FileInfo($Path)).Length -gt 67108864) { Add-Issue ('CSV 超过 64 MiB，拒绝读取: ' + $Path); $totals.analysis_truncated++; return 0L }
    $reader=New-Object IO.StreamReader($Path,[Text.Encoding]::UTF8,$true)
    $rows=0L
    try {
        $line=$reader.ReadLine(); if ($null -eq $line -or $line.Length -gt 16384) { throw 'CSV header 缺失/过长' }
        $header=[Draw3PerfWire]::Csv($line); $columns=@{}
        for ($i=0; $i -lt $header.Length; $i++) { if ($columns.ContainsKey($header[$i])) { throw 'CSV 重复列' }; $columns[$header[$i]]=$i }
        foreach ($field in $Required) { if (-not $columns.ContainsKey($field)) { throw "CSV 缺列 $field" } }
        while ($null -ne ($line=$reader.ReadLine())) {
            if ($rows -ge $Budget) { $totals.analysis_truncated++; Add-Issue ('达到分析行数界限: ' + $Path); break }
            $rows++
            try {
                if ($line.Length -gt 16384) { throw 'CSV 行超过 16 KiB' }
                $cells=[Draw3PerfWire]::Csv($line); if ($cells.Length -ne $header.Length) { throw 'CSV 列数不符' }
                $row=@{}; for ($i=0; $i -lt $header.Length; $i++) { $row[$header[$i]]=$cells[$i] }
                & $Action $row
            } catch { Add-Issue ([IO.Path]::GetFileName($Path) + ' 行 ' + $rows + ': ' + $_.Exception.Message); & $Action $null }
        }
    } catch { Add-Issue ($Path + ': ' + $_.Exception.Message) }
    finally { $reader.Dispose() }
    return $rows
}
function Lifecycle-Key($Row,[string]$AdmissionField) {
    return ([string][long]$Row.record_id+':'+[long]$Row.generation+':'+[long]$Row.sequence+':'+[long]$Row.source_qpc+':'+[long]$Row[$AdmissionField])
}
function Analyze-InputLifecycle([string]$Directory,[string]$HostName,$Session,$Initialization,[bool]$V5) {
    $lc=@{collected=$false;complete=$false;rows=0L;invalid=0L;gates=0L;gate_invalid=0L;by_key=@{};dequeued_by_backend=@{};dispositions=@{};reasons=@{};gate_sources=@{};published_matches=0L;published_missing=0L}
    $inputLifecycle.hosts[$HostName]=$lc
    $declared=($V5 -and $Session['schema_version'] -eq 2) -or @($Session['capabilities']) -contains 'input_lifecycle'
    if ($Session['raw_schemas'] -is [Collections.IDictionary]) {$declared=$declared -or $Session['raw_schemas'].ContainsKey('input-lifecycle.csv') -or $Session['raw_schemas']['input-events.csv'] -eq 2}
    if (-not $declared) { return $lc }
    $lc.collected=$true;$lc.complete=$true;if ($inputLifecycle.coverage -ne 'partial') {$inputLifecycle.coverage='collected'}
    try {
        foreach ($kind in @('lifecycle','admission')) {
            $seen=Get-PerfJsonInteger $Session ($kind+'_seen');$kept=Get-PerfJsonInteger $Session ($kind+'_retained');$dropped=Get-PerfJsonInteger $Session ($kind+'_dropped');$limit=4096;if ($kind -eq 'admission') {$limit=1024};$capacity=Get-PerfJsonInteger $Session ($kind+'_capacity') 1 $limit
            if ($seen -ne ($kept+$dropped) -or $kept -gt $capacity) {throw ($kind+' lifecycle accounting不符')}
            $inputLifecycle[$kind+'_seen']+=$seen;$inputLifecycle[$kind+'_retained']+=$kept;$inputLifecycle[$kind+'_dropped']+=$dropped
            if ($dropped -gt 0) {$lc.complete=$false;Add-Issue ($HostName+' '+$kind+' 容量掉样，落笔去向为部分证据')}
        }
        [void](Get-PerfJsonInteger $Session['raw_schemas'] 'input-lifecycle.csv' 1 1);[void](Get-PerfJsonInteger $Session['raw_schemas'] 'admission-events.csv' 1 1);[void](Get-PerfJsonInteger $Session['raw_schemas'] 'input-events.csv' 2 2)
    } catch {$lc.complete=$false;Add-Issue ($HostName+' input lifecycle: '+$_.Exception.Message)}
    # Host 换窗前会停掉旧生产者。RTS 自己也发布鼠标 Down，只认每次实际选中的后端。
    $inputRuns=@()
    if ($V5 -and $Initialization) {
        try {
            $events=$Initialization['events']
            if ((Get-PerfJsonInteger $Initialization 'events_dropped') -ne 0 -or
                (Get-PerfJsonInteger $Initialization 'events_seen' 0 128) -ne $events.Count) { throw '输入初始化记录不完整' }
            $previousEnd=0L
            foreach ($event in $events) {
                $stage=[string]$event['stage']
                if ($stage -cnotlike 'input_ready_*' -and $stage -cne 'input_unavailable') { continue }
                $start=Get-PerfJsonInteger $event 'start_qpc' 1
                $end=Get-PerfJsonInteger $event 'end_qpc' $start
                if ($start -lt $previousEnd) { throw '输入初始化重叠或逆序' }
                $previousEnd=$end
                $backend='unknown'
                if ($stage -cne 'input_unavailable') {
                    if (@('input_ready_rts_extended','input_ready_rts_basic_xy','input_ready_pointer','input_ready_win32_mouse') -cnotcontains $stage -or
                        $event['succeeded'] -isnot [bool] -or -not $event['succeeded'] -or (Get-PerfJsonInteger $event 'hresult') -ne 0) { throw '输入后端就绪记录无效' }
                    $backend=$stage.Substring('input_ready_'.Length)
                }
                $inputRuns+=@{start=$start;backend=$backend}
            }
        } catch { $inputRuns=@(); $lc.complete=$false; Add-Issue ($HostName+' '+$_.Exception.Message) }
    }
    $lifecycleNumericColumns=@('record_id','generation','sequence','tablet_context_id','contact_id','source_qpc','down_admission_revision','current_admission_revision','dequeue_qpc','decision_qpc','gate_flags','workspace','disposition','reason','related_record_id','related_generation')
    $action={param($row)
        if ($null -eq $row) {$lc.invalid++;return}
        foreach ($field in $lifecycleNumericColumns) {if ($field -ne 'disposition' -and $field -ne 'reason') {[void](Number $row $field)}}
        if ((Number $row 'record_id') -eq 0 -or (Number $row 'generation') -eq 0 -or (Number $row 'sequence') -eq 0 -or ((Number $row 'sequence') % 2) -ne 0) {throw 'Down生命周期身份无效'}
        $source=Number $row 'source_qpc';$dequeue=Number $row 'dequeue_qpc';$decision=Number $row 'decision_qpc'
        if ($source -eq 0 -or $dequeue -lt $source -or $decision -lt $dequeue) {throw 'Down生命周期时间无效/逆序'}
        if (@('accepted','rejected','suppressed','reconnected','unknown') -cnotcontains [string]$row.disposition) {throw 'Down disposition非法'}
        if (@('accepted','admission_blocked','admission_changed','selection','loading','stale_generation','init_pool_failed','model_reset_failed','model_down_failed','gesture_suppressed','gesture_pan','laser_additional','reconnected','unresolved') -cnotcontains [string]$row.reason) {throw 'Down reason非法'}
        $key=Lifecycle-Key $row 'down_admission_revision';if ($lc.by_key.ContainsKey($key)) {throw '重复Down生命周期身份'}
        # 开启触点发布早于初始化结束。按 Down 源时刻选本次启动，不能按稍后的出队时刻倒推。
        $backend='unknown'
        for ($i=$inputRuns.Count-1; $i -ge 0; $i--) {
            if ($source -ge $inputRuns[$i].start) { $backend=$inputRuns[$i].backend; break }
        }
        $row.requires_rts=($backend -ne 'pointer' -and $backend -ne 'win32_mouse')
        if ($V5) { Count-Key $lc.dequeued_by_backend $backend; Count-Key $inputLifecycle.dequeued_by_backend $backend }
        $lc.by_key[$key]=$row;$inputLifecycle.dequeued++
        Count-Key $lc.dispositions ([string]$row.disposition);Count-Key $inputLifecycle.dispositions ([string]$row.disposition);Count-Key $lc.reasons ([string]$row.reason);Count-Key $inputLifecycle.reasons ([string]$row.reason)
        if ($row.disposition -eq 'unknown') {Add-Issue ($HostName+' Down处理结果未完成: '+$key);$lc.complete=$false}
    }
    $remaining=[Math]::Min(4096,[Math]::Max(0,$rowBudget-[int]$inputLifecycle.dequeued))
    $lc.rows=Csv-Rows (Join-Path $Directory 'input-lifecycle.csv') $lifecycleNumericColumns $action $remaining
    if ($lc.rows -ne $Session['lifecycle_retained'] -or $lc.invalid -gt 0) {$lc.complete=$false;Add-Issue ($HostName+' 生命周期CSV缺行/非法或与retained不符')}
    $gateColumns=@('event_id','qpc','source','requested_blocked','old_revision','new_revision','base_blocked','shortcut_blocked','consumer_fatal');$gateIds=@{}
    $gateAction={param($row)
        if ($null -eq $row) {$lc.gate_invalid++;return}
        foreach ($field in @('event_id','qpc','old_revision','new_revision')) {[void](Number $row $field)}
        foreach ($field in @('requested_blocked','base_blocked','shortcut_blocked','consumer_fatal')) {[void](Flag $row $field)}
        if ((Number $row 'event_id') -eq 0 -or (Number $row 'qpc') -eq 0 -or $gateIds.ContainsKey([string]$row.event_id) -or (Number $row 'new_revision') -lt (Number $row 'old_revision')) {throw '门禁事件身份/版本非法'}
        if (@('initial','base','shortcut','fatal','target') -cnotcontains [string]$row.source) {throw '门禁来源非法'}
        $gateIds[[string]$row.event_id]=$true;Count-Key $lc.gate_sources ([string]$row.source);Count-Key $inputLifecycle.gate_sources ([string]$row.source)
    }
    $lc.gates=Csv-Rows (Join-Path $Directory 'admission-events.csv') $gateColumns $gateAction 1024
    if ($lc.gates -ne $Session['admission_retained'] -or $lc.gate_invalid -gt 0) {$lc.complete=$false;Add-Issue ($HostName+' 门禁CSV缺行/非法或与retained不符')}
    if (-not $lc.complete) {$inputLifecycle.coverage='partial'}
    return $lc
}
function Distribution($Values) {
    if ($null -eq $Values -or $Values.Count -eq 0) { return @{count=0;mean_ms=$null;p50_ms=$null;p90_ms=$null;p95_ms=$null;p99_ms=$null;max_ms=$null;standard_deviation_ms=$null;p99_reason='无有效样本'} }
    $array=$Values.ToArray(); [Array]::Sort($array); $n=$array.Length; $sum=0.0; $squares=0.0
    foreach ($v in $array) { $sum+=$v; $squares+=$v*$v }; $mean=$sum/$n
    $p99=$null; $reason='少于 1000 个有效样本，不报告 P99'
    if ($n -ge 1000) { $p99=$array[[int][Math]::Ceiling($n*0.99)-1]; $reason=$null }
    return @{count=$n;mean_ms=$mean;p50_ms=$array[[int][Math]::Ceiling($n*0.50)-1];p90_ms=$array[[int][Math]::Ceiling($n*0.90)-1];p95_ms=$array[[int][Math]::Ceiling($n*0.95)-1];p99_ms=$p99;max_ms=$array[$n-1];standard_deviation_ms=[Math]::Sqrt([Math]::Max(0.0,$squares/$n-$mean*$mean));p99_reason=$reason}
}
function Display-Number($Number) { if ($null -eq $Number) { return '不可用' }; return ([double]$Number).ToString('0.###',[Globalization.CultureInfo]::InvariantCulture) }
function Csv-Cell($Value) { return '"' + ([string]$Value).Replace('"','""') + '"' }

function Save-AnalysisCsv([string]$Path,$Columns,$Rows) {
    $writer=New-Object IO.StreamWriter($Path,$false,(New-Object Text.UTF8Encoding($true)))
    try { $writer.WriteLine(($Columns -join ',')); foreach ($item in $Rows) { $cells=@(); foreach ($name in $Columns) { $value=$item[$name]; if ($value -is [double]) {$value=$value.ToString('R',[Globalization.CultureInfo]::InvariantCulture)}; $cells+=(Csv-Cell $value) }; $writer.WriteLine(($cells -join ',')) } }
    finally {$writer.Dispose()}
}
function Keep-Slowest($List,$Item,[string]$Field,[int]$Limit=100) {
    if ($List.Count -lt $Limit) { [void]$List.Add($Item); return }
    $minimum=0; for ($index=1;$index -lt $List.Count;$index++) { if ($List[$index][$Field] -lt $List[$minimum][$Field]) {$minimum=$index} }
    if ($Item[$Field] -gt $List[$minimum][$Field]) {$List[$minimum]=$Item}
}
function Analyze-GraphicsHost([string]$Directory,[string]$HostName,$Session,[double]$Frequency) {
    $hc=@{resources=@{};detail_groups=@{};invalid=0L;prefix_rows=0L;slow_rows=0L;group_rows=0L;resource_rows=0L;detail_policy=$Session['graphics_detail_policy'];first_retained_qpc=$Session['first_retained_call_qpc'];last_retained_qpc=$Session['last_retained_call_qpc'];detail_dropped_after_qpc=$Session['graphics_detail_dropped_after_qpc'];sites=@{}}
    $graphics.hosts[$HostName]=$hc
    try {
        foreach ($kind in @('graphics_calls','slow_graphics_calls','resources')) {
            $seen=Get-PerfJsonInteger $Session ($kind+'_seen'); $retained=Get-PerfJsonInteger $Session ($kind+'_retained'); $dropped=Get-PerfJsonInteger $Session ($kind+'_dropped')
            if ($seen -ne ($retained+$dropped)) { throw ($kind+' seen != retained+dropped') }
            $target=$kind; if ($kind -eq 'graphics_calls') {$target='calls'}; if ($kind -eq 'slow_graphics_calls') {$target='slow_calls'}
            $graphics[$target+'_seen']+=$seen; $graphics[$target+'_retained']+=$retained; $graphics[$target+'_dropped']+=$dropped
            if ($dropped -gt 0 -and ($kind -ne 'slow_graphics_calls' -or $Session['graphics_calls_dropped'] -gt 0)) { $graphics.coverage='partial'; Add-Issue ($HostName+' '+$kind+' 容量满，明细仅覆盖有限前缀') }
        }
        [void](Get-PerfJsonInteger $Session 'graphics_call_capacity' 1 8192); [void](Get-PerfJsonInteger $Session 'slow_graphics_call_capacity' 1 4096); [void](Get-PerfJsonInteger $Session 'resource_capacity' 1 512); [void](Get-PerfJsonInteger $Session 'graphics_group_capacity' 1 2048)
        foreach ($pair in @(@('graphics_calls_retained','graphics_call_capacity'),@('slow_graphics_calls_retained','slow_graphics_call_capacity'),@('resources_retained','resource_capacity'),@('graphics_groups_retained','graphics_group_capacity'))) {if ((Get-PerfJsonInteger $Session $pair[0]) -gt (Get-PerfJsonInteger $Session $pair[1])) {throw ('retained超过声明capacity: '+$pair[0])}}
        if ((Get-PerfJsonString $Session 'graphics_accounting') -cne 'non_nested_leaf_intervals_split_at_frame_start' -or (Get-PerfJsonString $Session 'graphics_detail_policy') -cne 'prefix_plus_independent_slow_prefix') { throw 'graphics accounting/detail policy 不支持' }
        foreach ($field in @('graphics_group_calls_dropped','graphics_invalid_intervals','graphics_nested_calls','graphics_unknown_resources','graphics_site_collisions','graphics_cross_frame_calls','graphics_group_overflows','graphics_arithmetic_overflows')) { $hc[$field]=Get-PerfJsonInteger $Session $field }
        $graphics.group_calls_dropped+=$hc.graphics_group_calls_dropped;$graphics.site_collisions+=$hc.graphics_site_collisions
        foreach ($field in @('graphics_group_calls_dropped','graphics_invalid_intervals','graphics_nested_calls','graphics_site_collisions','graphics_cross_frame_calls','graphics_group_overflows','graphics_arithmetic_overflows')) { if ($hc[$field] -gt 0) {Add-Issue ($HostName+' '+$field+'='+$hc[$field]+'，覆盖为部分证据');$graphics.coverage='partial'} }
        $allocated=Get-PerfJsonInteger $Session 'allocated_payload_bytes'; $budget=Get-PerfJsonInteger $Session 'payload_budget_bytes' 1 33554432; $legacy=Get-PerfJsonInteger $Session 'legacy_payload_upper_bound_bytes'
        if ($allocated -gt $budget -or ($allocated+$legacy) -gt 67108864) {throw '固定 payload 账本超出32/64MiB合同'}
        $componentSum=0L;if ($Session['payload_components'] -isnot [Collections.IDictionary]) {throw 'v2缺少payload_components实账'}
        foreach ($component in $Session['payload_components'].Values) {$rowBytes=Get-PerfJsonInteger $component 'row_bytes';$capacity=Get-PerfJsonInteger $component 'capacity';$bytes=Get-PerfJsonInteger $component 'bytes';if ([decimal]$rowBytes*$capacity -ne $bytes) {throw 'payload component sizeof×capacity不符'};$componentSum+=$bytes}
        if ($componentSum -ne $allocated) {throw 'payload_components总和与allocated_payload_bytes不符'}
        if ($Session['graphics_sites'] -isnot [Collections.IList] -or $Session['graphics_sites'].Count -gt 512) {throw 'graphics_sites缺失或超界'}
        foreach ($site in $Session['graphics_sites']) {$siteId=Get-PerfJsonInteger $site 'site_id' 1 4294967295;$siteName=Get-PerfJsonString $site 'name';if ($hc.sites.ContainsKey([string]$siteId)) {throw '重复site_id'};$hc.sites[[string]$siteId]=$siteName}
    } catch { Add-Issue ($HostName+' graphics session: '+$_.Exception.Message); $graphics.coverage='partial' }
    $resourceColumns=@('resource_id','device_epoch','resource_kind','resource_role','site_id','descriptor_available','byte_width','width','height','format','usage','bind_flags','cpu_access_flags','misc_flags','structure_byte_stride','created_qpc','destroyed_qpc','create_hresult')
    $resourceAction={param($row)
        if ($null -eq $row) {$hc.invalid++;return}
        foreach ($name in @('resource_id','device_epoch','site_id','byte_width','width','height','format','usage','bind_flags','cpu_access_flags','misc_flags','structure_byte_stride','created_qpc','destroyed_qpc')) {[void](Number $row $name)}
        [void](Signed $row 'create_hresult'); [void](Flag $row 'descriptor_available')
        $id=Number $row 'resource_id'; if ($id -eq 0 -or $hc.resources.ContainsKey([string]$id)) {throw '资源ID为0或重复'}
        if (@('unknown','buffer','texture1d','texture2d','texture3d') -cnotcontains [string]$row.resource_kind) {throw 'resource_kind 非法'}
        if ($graphicsRoles -cnotcontains [string]$row.resource_role) {throw 'resource role枚举非法'}
        if (-not $hc.sites.ContainsKey([string]$row.site_id)) {Add-Issue ($HostName+' resource '+$id+':site字典缺失');$graphics.coverage='partial'}
        $hc.resources[[string]$id]=$row
    }
    $hc.resource_rows=Csv-Rows (Join-Path $Directory 'resources.csv') $resourceColumns $resourceAction 512
    if ($hc.resource_rows -ne $Session['resources_retained']) {Add-Issue ($HostName+' resources CSV行数与retained不符')}
    $columns=@('call_serial','frame_serial','device_epoch','resource_id','related_resource_id','site_id','operation','resource_role','pass','start_qpc','end_qpc','valid_interval','hresult_available','hresult','subresource','map_type','map_flags','offset_bytes','size_bytes','argument0','argument1','parent_call_serial','attribution','accounting_valid','resource_available','depth')
    $details=@{}
    foreach ($stream in @('graphics-calls.csv','slow-graphics-calls.csv')) {
        $streamSeen=@{}
        $callAction={param($row)
            if ($null -eq $row) {$hc.invalid++;$graphics.invalid_detail_calls++;return}
            foreach ($name in @('call_serial','frame_serial','device_epoch','resource_id','related_resource_id','site_id','start_qpc','end_qpc','subresource','map_type','map_flags','offset_bytes','size_bytes','argument0','argument1','parent_call_serial','depth')) {[void](Number $row $name)}
            foreach ($name in @('valid_interval','accounting_valid','hresult_available','resource_available')) {[void](Flag $row $name)}
            $serial=Number $row 'call_serial'; if ($serial -eq 0 -or $streamSeen.ContainsKey([string]$serial)) {throw '重复调用ID'}; $streamSeen[[string]$serial]=$true
            if ($details.ContainsKey([string]$serial)) { foreach ($name in $columns) {if ([string]$row[$name] -cne [string]$details[[string]$serial][$name]) {throw '完整/慢前缀的同调用原始字段不符'}}; return }
            $details[[string]$serial]=$row; $graphics.unique_detail_calls++
            if ($graphicsOperations -cnotcontains [string]$row.operation -or $graphicsAttributions -cnotcontains [string]$row.attribution -or $graphicsRoles -cnotcontains [string]$row.resource_role -or $graphicsPasses -cnotcontains [string]$row.pass) {throw 'call operation/role/pass/attribution枚举非法'}
            $a=Number $row 'start_qpc'; $b=Number $row 'end_qpc'; $valid=Flag $row 'valid_interval'; $accounting=Flag $row 'accounting_valid'; $hr=$null
            if (Flag $row 'hresult_available') {$hr=Signed $row 'hresult'} elseif ([string]$row.hresult -ne '') {throw 'void API 不应伪造HRESULT'}
            if ($valid -and ($a -eq 0 -or $b -lt $a)) {throw '有效调用却缺少单调时钟'}
            if ($accounting -and (-not $valid -or (Number $row 'parent_call_serial') -ne 0)) {throw 'nested/非法区间不能声明accounting_valid'}
            $duration=$null; if ($valid) {$duration=[double]($b-$a)*1000.0/$Frequency}
            $resource=$hc.resources[[string]$row.resource_id]
            if ($resource -and (Number $resource 'device_epoch') -ne (Number $row 'device_epoch')) {throw 'resource epoch不符'}
            if ((Flag $row 'resource_available') -and ((Number $row 'resource_id') -eq 0 -or -not $resource)) {Add-Issue ($HostName+' call '+$serial+':资源描述前缀缺失');$graphics.coverage='partial'}
            $facts=$frameIndex[$HostName+':'+$row.frame_serial]
            if ($facts -and $facts.epoch -ne (Number $row 'device_epoch')) {throw 'call frame epoch不符'}
            if (-not $hc.sites.ContainsKey([string]$row.site_id)) {Add-Issue ($HostName+' call '+$serial+':site字典缺失');$graphics.coverage='partial'}
            $entry=@{host=$HostName;site=$hc.sites[[string]$row.site_id];source_file=$stream;source_row=$streamSeen.Count;call_serial=$serial;frame_serial=$row.frame_serial;device_epoch=$row.device_epoch;resource_id=$row.resource_id;related_resource_id=$row.related_resource_id;resource_role=$row.resource_role;operation=$row.operation;pass=$row.pass;site_id=$row.site_id;attribution=$row.attribution;duration_ms=$duration;valid_interval=$valid;accounting_valid=$accounting;hresult_available=$row.hresult_available;hresult=$hr;map_type=$row.map_type;map_flags=$row.map_flags;offset_bytes=$row.offset_bytes;size_bytes=$row.size_bytes;resource_byte_width=$null;frame_work_ms=$null;frame_owner_cpu_ms=$null;frame_draw_calls=$null;frame_map_calls=$null;frame_consumed_count=$null;output_target=$null;tool_mask=$null;start_qpc=$a;end_qpc=$b;parent_call_serial=$row.parent_call_serial}
            if ($resource) {$entry.resource_byte_width=$resource.byte_width}
            if ($facts) {
                $entry.frame_work_ms=$facts.work_ms;$entry.frame_owner_cpu_ms=$facts.thread_cpu_ms;$entry.frame_draw_calls=$facts.draw_calls;$entry.frame_map_calls=$facts.map_calls;$entry.frame_consumed_count=$facts.consumed_count;$entry.output_target=$facts.target;$entry.tool_mask=$facts.tool_mask
                if ($accounting -and @('frame','split_prior_frame') -ccontains [string]$row.attribution) {
                    $left=[Math]::Max($a,$facts.start);$right=[Math]::Min($b,$facts.end)
                    if ($b -gt $facts.end -or ($row.attribution -eq 'frame' -and $a -lt $facts.start)) {throw '调用帧归属边界不符'}
                    if ($right -ge $left) {[void]$facts.call_intervals.Add(@{start=$left;end=$right})}
                }
                if ($valid) {Keep-Slowest $facts.top_calls $entry 'duration_ms' 3}
            } elseif ($row.attribution -eq 'frame' -and (Number $row 'frame_serial') -gt 0) {Add-Issue ($HostName+' call '+$serial+':关联帧未保留');$graphics.coverage='partial'}
            if ($valid) {
                Keep-Slowest $graphicsTop $entry 'duration_ms'
                $key=$row.site_id+'|'+$row.operation+'|'+$row.resource_role+'|'+$row.pass+'|'+$row.attribution
                if (-not $hc.detail_groups.ContainsKey($key)) {$hc.detail_groups[$key]=@{values=(New-Object 'Collections.Generic.List[double]');calls=0L;failed=0L;bytes=0L}}
                $g=$hc.detail_groups[$key];$g.calls++;$g.values.Add($duration);$g.bytes+=(Number $row 'size_bytes');if ($null -ne $hr -and $hr -lt 0) {$g.failed++}
            } else {$graphics.invalid_detail_calls++}
        }
        $limit=8192;if ($stream -eq 'slow-graphics-calls.csv') {$limit=4096}
        $rows=Csv-Rows (Join-Path $Directory $stream) $columns $callAction $limit
        $kind='graphics_calls';if ($stream -eq 'slow-graphics-calls.csv') {$kind='slow_graphics_calls';$hc.slow_rows=$rows} else {$hc.prefix_rows=$rows}
        if ($rows -ne $Session[$kind+'_retained']) {Add-Issue ($HostName+' '+$stream+' 行数与retained不符')}
    }
    $groupSeen=@{};$groupKeys=@{};$hc.group_call_sum=0L
    $groupColumns=@('group_id','site_id','operation','resource_role','pass','attribution','calls_seen','valid_calls','invalid_calls','failed_calls','hresult_calls','size_bytes','total_qpc','min_qpc','max_qpc','max_call_serial','max_frame_serial','arithmetic_overflow')
    $groupAction={param($row)
        if ($null -eq $row) {$hc.invalid++;return}
        foreach ($name in @('group_id','site_id','calls_seen','valid_calls','invalid_calls','failed_calls','hresult_calls','size_bytes','total_qpc','max_call_serial','max_frame_serial')) {[void](Number $row $name)}; [void](Flag $row 'arithmetic_overflow')
        if ((Number $row 'valid_calls') -gt 0) {[void](Number $row 'min_qpc');[void](Number $row 'max_qpc')}
        $id=[string]$row.group_id;if ($groupSeen.ContainsKey($id)) {throw '重复group_id'};$groupSeen[$id]=$true
        if ((Number $row 'group_id') -eq 0 -or $graphicsOperations -cnotcontains [string]$row.operation -or $graphicsRoles -cnotcontains [string]$row.resource_role -or $graphicsPasses -cnotcontains [string]$row.pass -or $graphicsAttributions -cnotcontains [string]$row.attribution) {throw 'group ID/枚举非法'}
        if (-not $hc.sites.ContainsKey([string]$row.site_id)) {Add-Issue ($HostName+' group '+$id+':site字典缺失');$graphics.coverage='partial'}
        if ((Number $row 'calls_seen') -ne ((Number $row 'valid_calls')+(Number $row 'invalid_calls')) -or (Number $row 'failed_calls') -gt (Number $row 'hresult_calls') -or (Number $row 'hresult_calls') -gt (Number $row 'calls_seen')) {throw 'graphics group 分母不符'}
        $key=$row.site_id+'|'+$row.operation+'|'+$row.resource_role+'|'+$row.pass+'|'+$row.attribution
        if ($groupKeys.ContainsKey($key)) {throw '同group key换ID重复'};$groupKeys[$key]=$true
        if ((Number $row 'valid_calls') -gt 0 -and -not (Flag $row 'arithmetic_overflow')) {$minimum=Number $row 'min_qpc';$maximum=Number $row 'max_qpc';$total=Number $row 'total_qpc';$validCount=Number $row 'valid_calls';if ($minimum -gt $maximum -or [decimal]$minimum*$validCount -gt $total -or [decimal]$maximum*$validCount -lt $total) {throw 'group min/max/total不符'}}
        $d=Distribution $null;if ($hc.detail_groups.ContainsKey($key)) {$d=Distribution $hc.detail_groups[$key].values}
        $g=@{host=$HostName;site=$hc.sites[[string]$row.site_id];group_id=$row.group_id;site_id=$row.site_id;operation=$row.operation;resource_role=$row.resource_role;pass=$row.pass;attribution=$row.attribution;calls_seen=(Number $row 'calls_seen');valid_calls=(Number $row 'valid_calls');invalid_calls=(Number $row 'invalid_calls');failed_calls=(Number $row 'failed_calls');hresult_calls=(Number $row 'hresult_calls');size_bytes=(Number $row 'size_bytes');total_ms=$null;min_ms=$null;max_ms=$null;max_call_serial=$row.max_call_serial;max_frame_serial=$row.max_frame_serial;detail_distribution=$d;detail_samples=$d.count;detail_p50_ms=$d.p50_ms;detail_p95_ms=$d.p95_ms;detail_max_ms=$d.max_ms;percentile_scope='deduplicated_prefix_plus_slow_prefix_selection_biased'}
        if (-not (Flag $row 'arithmetic_overflow') -and $g.valid_calls -gt 0) {$g.total_ms=[double](Number $row 'total_qpc')*1000.0/$Frequency;$g.min_ms=[double](Number $row 'min_qpc')*1000.0/$Frequency;$g.max_ms=[double](Number $row 'max_qpc')*1000.0/$Frequency}
        $hc.group_call_sum+=$g.calls_seen
        [void]$graphics.groups.Add($g)
    }
    $hc.group_rows=Csv-Rows (Join-Path $Directory 'graphics-groups.csv') $groupColumns $groupAction 2048
    if ($hc.group_rows -ne $Session['graphics_groups_retained']) {Add-Issue ($HostName+' graphics groups 行数与retained不符')}
    if ($hc.group_call_sum -ne ($Session['graphics_calls_seen']-$Session['graphics_group_calls_dropped'])) {Add-Issue ($HostName+' graphics groups全程调用数与seen/group-dropped不符')}
    $hc.resource_descriptors=$hc.resources.Count;$hc.detail_group_count=$hc.detail_groups.Count;$hc.site_count=$hc.sites.Count;$hc.Remove('resources');$hc.Remove('detail_groups');$hc.Remove('sites')
    foreach ($fact in $frameIndex.Values) {
        if ($fact.host -ne $HostName) {continue}
        $union=0L;$right=$null
        foreach ($part in @($fact.call_intervals | Sort-Object -Property @{Expression={$_.start}})) {if ($null -eq $right -or $part.start -gt $right) {$union+=$part.end-$part.start;$right=$part.end} elseif ($part.end -gt $right) {$union+=$part.end-$right;$right=$part.end}}
        $fact.detail_union_ms=[double]$union*1000.0/$Frequency
        $fact.detail_unattributed_ms=$fact.work_ms-$fact.detail_union_ms
        $fact.detail_union_policy='retained_accounting_valid_leaf_union_within_frame_only'
        $labels=@();foreach ($call in @($fact.top_calls | Sort-Object -Property @{Expression={$_.duration_ms};Descending=$true})) {$labels+=($call.operation+'/'+$call.resource_role+'#'+$call.resource_id+'@'+$call.site_id+' '+(Display-Number $call.duration_ms)+'ms')};$fact.top_calls_text=$labels -join '; '
        if ($fact.entry) {$fact.entry.graphics_leaf_ms=$fact.graphics_leaf_ms;$fact.entry.graphics_unattributed_ms=$fact.graphics_residual_ms;$fact.entry.detail_union_ms=$fact.detail_union_ms;$fact.entry.top_graphics_calls=$fact.top_calls_text}
        # 报告仅保留有限明细的并集，不用它补造已饱和后的调用时间。
        $fact.Remove('call_intervals');$fact.Remove('top_calls')
    }
}
function Write-GraphicsAnalysisFiles([string]$Root) {
    Save-AnalysisCsv (Join-Path $Root 'graphics-call-summary.csv') @('host','group_id','site_id','site','operation','resource_role','pass','attribution','calls_seen','valid_calls','invalid_calls','failed_calls','hresult_calls','size_bytes','total_ms','min_ms','max_ms','max_call_serial','max_frame_serial','detail_samples','detail_p50_ms','detail_p95_ms','detail_max_ms','percentile_scope') @($graphics.groups | Sort-Object -Property @{Expression={$_.total_ms};Descending=$true})
    Save-AnalysisCsv (Join-Path $Root 'top-long-graphics-calls.csv') @('host','site','source_file','source_row','call_serial','frame_serial','device_epoch','resource_id','related_resource_id','resource_role','operation','pass','site_id','attribution','duration_ms','valid_interval','accounting_valid','hresult_available','hresult','map_type','map_flags','offset_bytes','size_bytes','resource_byte_width','frame_work_ms','frame_owner_cpu_ms','frame_draw_calls','frame_map_calls','frame_consumed_count','output_target','tool_mask','start_qpc','end_qpc','parent_call_serial') @($graphicsTop | Sort-Object -Property @{Expression={$_.duration_ms};Descending=$true})
    Save-AnalysisCsv (Join-Path $Root 'frame-graphics-summary.csv') @('host','serial','epoch','target','tool_mask','draw_calls','map_calls','consumed_count','work_ms','thread_cpu_ms','graphics_summary_valid','graphics_call_count','graphics_invalid_count','graphics_invalid_mask','graphics_leaf_ms','graphics_residual_ms','detail_union_ms','detail_unattributed_ms','detail_union_policy','top_calls_text') @($frameIndex.Values | Sort-Object host,serial)
}

function Analyze-ResourceMatrix([string]$Root,$Launch) {
    # 对照失败与产品采集完整性分开；其 CSV 错误写入矩阵自己的 issues。
    $issues=New-Object Collections.ArrayList; $totals=@{analysis_truncated=0L;validation_issues=0L}
    $ms=@{status='not_collected';reason='没有资源矩阵；v1原包未采集该对照';cases=(New-Object Collections.ArrayList);pairs=(New-Object Collections.ArrayList);upload_pairs=(New-Object Collections.ArrayList);issues=$issues}
    $matrixRoot=Join-Path $Root 'resource-probes';$matrixPath=Join-Path $matrixRoot 'matrix.json'
    $csvRows=New-Object Collections.ArrayList
    if (-not [IO.File]::Exists($matrixPath)) {Save-AnalysisCsv (Join-Path $Root 'resource-probe-comparison.csv') @('case_id','status','reason','identity_verified','measure_api_sum_ms','hardware_to_warp_measure_ratio') @();return $ms}
    try {
        $matrix=Read-PerfJson $matrixPath;[void](Get-PerfJsonInteger $matrix 'schema_version' 1 1);$revision=Get-PerfJsonInteger $matrix 'probe_revision' 2 3
        $ms.status=[string]$matrix['status'];$ms.reason=[string]$matrix['reason'];$ms['profile']=$matrix['profile']
        if (@('complete','partial','skipped','running') -cnotcontains $ms.status) {throw '未知matrix status'}
        if ($ms.status -eq 'skipped') {return $ms}
        if ($ms.status -eq 'running') {$ms.status='partial';$ms.reason='父矩阵未完成，保留已落盘case'}
        if (-not $Launch -or (Get-PerfJsonString $matrix 'session_id') -cne [string]$Launch['session_id'] -or (Get-PerfJsonString $matrix 'exe_path') -cne [string]$Launch['exe_path']) {throw 'matrix与原始产品会话身份不符'}
        if ($matrix['product_stopped_confirmed'] -isnot [bool] -or $matrix['product_stopped_confirmed'] -ne $true -or $matrix['normal_shutdown'] -isnot [bool] -or $matrix['normal_shutdown'] -ne $true) {throw 'matrix缺少产品已停止/正常退出门证据'}
        $expected=$matrix['expected_cases'];$entries=$matrix['cases'];$list=$matrix['list']
        if ($expected -isnot [Collections.IList] -or $entries -isnot [Collections.IList] -or $expected.Count -gt 64 -or $entries.Count -gt 64) {throw 'matrix case列表超界/类型非法'}
        if ($expected.Count -eq 0) {return $ms}
        if ((Test-PerfProbeContract $list) -ne $revision -or $matrix['profile'] -cne $list['profile'] -or (Get-PerfJsonInteger $list 'case_count' 1 64) -ne $expected.Count) {throw 'matrix list能力/版本/数量不符'}
        $definitions=@{};$caseDirectories=@{};$caseOrdinal=0;foreach ($case in $expected) {$id=Get-PerfJsonString $case 'case_id';if ($id -cnotmatch '^[a-z0-9][a-z0-9_-]{0,95}$' -or $definitions.ContainsKey($id)) {throw 'matrix重复或非法case ID'};$definitions[$id]=$case;$caseOrdinal++;$caseDirectories[$id]='c'+$caseOrdinal.ToString('D3')}
        $seen=@{};$profiles=@{};$uploadWorkloads=@{}
        foreach ($case in $expected) {if ($case.ContainsKey('paired_workload')) {$key=[string]$case['requested_backend']+'/'+[string]$case['paired_workload'];if (-not $uploadWorkloads.ContainsKey($key)) {$uploadWorkloads[$key]=@{}}}}
        foreach ($entry in $entries) {
            $id=[string]$entry['case_id'];$case=$definitions[$id]
            if (-not $case -or $seen.ContainsKey($id)) {throw 'matrix未知/重复case结果'};$seen[$id]=$true
            $caseSummary=@{case_id=$id;profile_id=$case['profile_id'];requested_backend=$case['requested_backend'];status=$entry['status'];reason=$entry['reason'];identity_verified=$false;resource_bytes=$case['resource_bytes'];write_bytes=$case['write_bytes'];draws_per_iteration=$case['draws_per_iteration'];update_method=$case['update_method'];constant_write_method=$case['constant_write_method'];paired_workload=$case['paired_workload'];upload_policy=$case['upload_policy'];effective_upload_policy=$null;cold_api_sum_ms=$null;warmup_api_sum_ms=$null;measure_api_sum_ms=$null;drain_api_sum_ms=$null;thread_cpu_ms=$null;process_cpu_ms=$null;hardware_to_warp_measure_ratio=$null;operations=@{};gpu_status=$null}
            [void]$ms.cases.Add($caseSummary);[void]$csvRows.Add($caseSummary)
            if ($entry['status'] -eq 'skipped') {continue}
            $caseLeaf=Get-PerfJsonString $entry 'directory';if ($caseLeaf -cnotmatch '^c[0-9]{3}$' -or $caseLeaf -cne $caseDirectories[$id]) {throw 'matrix case相对目录非法/顺序不符'}
            $caseDirectory=Join-Path $matrixRoot $caseLeaf
            try {
                $request=Read-PerfJson (Join-Path $caseDirectory 'request.json');$observed=Read-PerfJson (Join-Path $caseDirectory 'worker-status.json')
                [void](Get-PerfJsonInteger $observed 'schema_version' 1 1);[void](Get-PerfJsonInteger $observed 'pid' 1 2147483647)
                if ((Get-PerfJsonString $request 'session_id') -cne [string]$matrix['session_id'] -or (Get-PerfJsonString $request 'case_id') -cne $id -or (Get-PerfJsonString $request 'exe_sha256') -cne (Get-PerfJsonString $matrix 'exe_sha256') -or (Get-PerfJsonString $request 'exe_path') -cne [string]$matrix['exe_path']) {throw 'request/parent会话或EXE SHA身份不符'}
                $originalDirectory=Get-PerfJsonString $request 'output_directory'
                $start=Read-PerfJson (Join-Path $caseDirectory 'probe-start.json');$result=Read-PerfJson (Join-Path $caseDirectory 'probe-result.json')
                $caseSummary.status=Test-PerfProbeResult $result $start $list $case ([string]$matrix['session_id']) $originalDirectory $observed $caseDirectory
                $caseSummary.identity_verified=$true;$caseSummary.reason=$result['reason'];$caseSummary.thread_cpu_ms=$result['thread_cpu_ms'];$caseSummary.process_cpu_ms=$result['process_cpu_ms'];$caseSummary.gpu_status=$result['gpu_status']
                foreach ($field in @('status','exit_code','pid','process_start_filetime_utc','exe_path','stopped_confirmed')) {if ([string]$observed[$field] -cne [string]$entry['worker'][$field]) {throw ('matrix/worker-status不符: '+$field)}}
                $frequency=[double](Get-PerfJsonInteger $result 'qpc_frequency');$phaseSums=@{cold=0.0;warmup=0.0;measure=0.0;drain=0.0;initialization=0.0};$phaseCounts=@{cold=0L;warmup=0L;measure=0L;drain=0L;initialization=0L};$phaseIterations=@{cold=@{};warmup=@{};measure=@{};drain=@{};initialization=@{}};$callIds=@{};$rawDrawCounts=@{};$gpuDrawCounts=@{};$pairedUploads=@{}
                $before=[long]$totals.validation_issues;$resourceTable=@{}
                $resourceAction={param($resource)
                    if ($null -eq $resource) {return}
                    foreach ($field in @('resource_id','byte_width','width','height','format','usage','bind_flags','cpu_access_flags','misc_flags','structure_byte_stride')) {[void](Number $resource $field)};[void](Signed $resource 'create_hresult')
                    $resourceId=Number $resource 'resource_id';if ($resourceId -eq 0 -or $resourceTable.ContainsKey([string]$resourceId)) {throw 'probe resource ID为0/重复'}
                    if (@('buffer','texture2d') -cnotcontains [string]$resource.resource_kind -or -not [string]$resource.role) {throw 'probe resource kind/role非法'}
                    $resourceTable[[string]$resourceId]=$resource
                }
                $resourceRows=Csv-Rows (Join-Path $caseDirectory 'resources.csv') @('resource_id','role','resource_kind','byte_width','width','height','format','usage','bind_flags','cpu_access_flags','misc_flags','structure_byte_stride','create_hresult') $resourceAction 64
                $caseSummary['resources']=$resourceTable.Values;$caseSummary['resource_rows']=$resourceRows
                if ($caseSummary.status -eq 'complete' -and $resourceRows -eq 0) {throw 'probe complete缺少资源描述'}
                if ($case.ContainsKey('paired_workload') -and $caseSummary.status -eq 'complete') {
                    $primary=$resourceTable['1'];$composite=$resourceTable['8'];$target=$resourceTable['3']
                    if (-not $primary -or -not $composite -or -not $target -or (Number $primary 'byte_width') -ne $case['resource_bytes'] -or (Number $composite 'byte_width') -ne 256 -or (Number $composite 'usage') -ne 2 -or (Number $composite 'structure_byte_stride') -ne 16 -or (Number $target 'width') -ne $case['width'] -or (Number $target 'height') -ne $case['height']) {throw 'v3成对资源描述/目标尺寸不符'}
                    $usage=2;$cpuAccess=65536;if ($case['upload_policy'] -ceq 'compatibility_default') {$usage=0;$cpuAccess=0}
                    if ((Number $primary 'usage') -ne $usage -or (Number $primary 'cpu_access_flags') -ne $cpuAccess -or (Number $composite 'cpu_access_flags') -ne 65536) {throw 'v3上传资源usage/CPU权限不符'}
                    $caseSummary.effective_upload_policy=Get-PerfJsonString $result 'effective_upload_policy'
                    if (($usage -eq 0 -and $caseSummary.effective_upload_policy -cne 'default_update_subresource') -or ($usage -eq 2 -and @('dynamic_discard_then_no_overwrite','dynamic_discard_each_batch') -cnotcontains $caseSummary.effective_upload_policy)) {throw 'v3实际上传策略不符'}
                }
                $probeGpu=@{rows=0L;statuses=@{};ready_samples=0L;ready_draw_samples=0L;ready_measure_draw_samples=0L;draw_calls=0L;empty_or_unmeasured_samples=0L;command_interval=$null;draw_command_interval=$null;evidence_reason='没有ready且带真实Draw/完整marker的GPU样本；不填0'}
                $gpuValues=New-Object 'Collections.Generic.List[double]';$gpuDrawValues=New-Object 'Collections.Generic.List[double]';$gpuMeasureValues=New-Object 'Collections.Generic.List[double]';$gpuIds=@{}
                $probeGpuAction={param($sample)
                    if ($null -eq $sample) {return}
                    foreach ($field in @('iteration','frequency','begin_timestamp','end_timestamp','draw_calls','marker_mask')) {[void](Number $sample $field)}
                    $phase=[string]$sample.phase;$iteration=Number $sample 'iteration'
                    if (@('cold','warmup','measure') -cnotcontains $phase -or $iteration -gt 5 -or ($phase -eq 'cold' -and $iteration -ne 0) -or ($phase -eq 'warmup' -and $iteration -ne 1) -or ($phase -eq 'measure' -and $iteration -lt 2) -or $gpuIds.ContainsKey([string]$iteration)) {throw 'probe GPU phase/iteration重复或非法'}
                    $gpuIds[[string]$iteration]=$true;$gpuStatus=[string]$sample.status;$gpuDrawCounts[$phase+'/'+$iteration]=(Number $sample 'draw_calls')
                    if (@('not_started','ready','pending','disjoint','invalid','query_failed') -cnotcontains $gpuStatus) {throw 'probe GPU未知状态'}
                    $probeGpu.rows++;Count-Key $probeGpu.statuses $gpuStatus;$probeGpu.draw_calls+=(Number $sample 'draw_calls')
                    if ((Number $sample 'marker_mask') -gt 3) {throw 'probe GPU marker mask非法'}
                    if ($gpuStatus -eq 'ready') {
                        $freq=Number $sample 'frequency';$a=Number $sample 'begin_timestamp';$b=Number $sample 'end_timestamp'
                        if ($freq -le 0 -or $a -eq 0 -or $b -lt $a -or (Number $sample 'marker_mask') -ne 3) {throw 'probe ready GPU缺少有效端点/frequency/marker'}
                        $ms=[double]($b-$a)*1000.0/$freq;$probeGpu.ready_samples++;$gpuValues.Add($ms)
                        if ((Number $sample 'draw_calls') -gt 0) {$probeGpu.ready_draw_samples++;$gpuDrawValues.Add($ms);if ($phase -eq 'measure') {$probeGpu.ready_measure_draw_samples++;$gpuMeasureValues.Add($ms)}}
                        else {$probeGpu.empty_or_unmeasured_samples++}
                    } else {$probeGpu.empty_or_unmeasured_samples++}
                }
                $probeGpuRows=Csv-Rows (Join-Path $caseDirectory 'gpu.csv') @('phase','iteration','status','frequency','begin_timestamp','end_timestamp','draw_calls','marker_mask') $probeGpuAction 6
                if ($probeGpuRows -ne 6 -or $gpuIds.Count -ne 6) {throw 'probe GPU固定6个阶段行缺失/多余'}
                $probeGpu.command_interval=Distribution $gpuValues;$probeGpu.draw_command_interval=Distribution $gpuDrawValues
                $caseSummary['measure_gpu_interval_sum_ms']=$null
                if ($gpuMeasureValues.Count -eq 4) {$sum=0.0;foreach ($value in $gpuMeasureValues) {$sum+=$value};$caseSummary['measure_gpu_interval_sum_ms']=$sum}
                if ($probeGpu.ready_draw_samples -gt 0) {$probeGpu.evidence_reason='实际Draw的immediate命令流区间，含CPU提交空隙；不是shader纯忙时'}
                if ($probeGpu.ready_samples -gt 0 -and $probeGpu.ready_draw_samples -eq 0) {$probeGpu.evidence_reason='仅clear/copy/readback命令窗口，没有Draw；不能评价shader'}
                if ($Case['draws_per_iteration'] -eq 0 -and $probeGpu.statuses['not_started'] -eq 6) {$probeGpu.evidence_reason='CPU-only更新对照未开启GPU query；not_started合法且没有GPU时间'}
                $caseSummary['gpu_coverage']=$probeGpu
                $caseSummary['gpu_ready_draw_samples']=$probeGpu.ready_draw_samples;$caseSummary['gpu_ready_samples']=$probeGpu.ready_samples;$caseSummary['gpu_nonready_samples']=$probeGpu.rows-$probeGpu.ready_samples;$caseSummary['gpu_evidence_reason']=$probeGpu.evidence_reason
                $rawAction={param($call)
                    if ($null -eq $call) {return}
                    $serial=Number $call 'call_serial';if ($serial -eq 0 -or $callIds.ContainsKey([string]$serial)) {throw 'probe重复调用ID'};$callIds[[string]$serial]=$true
                    foreach ($field in @('iteration','resource_id','related_resource_id','map_type','map_flags','subresource','offset_bytes','size_bytes','vertex_count','instance_count')) {[void](Number $call $field)}
                    $phase=[string]$call.phase;if (-not $phaseSums.ContainsKey($phase)) {throw 'probe未知phase'}
                    if ([string]$call.operation -ceq 'draw') {Count-Key $rawDrawCounts ($phase+'/'+(Number $call 'iteration'))}
                    if ($case.ContainsKey('paired_workload') -and [string]$call.operation -ceq 'draw' -and ((Number $call 'vertex_count') -ne 6 -or (Number $call 'instance_count') -ne 1 -or @('1','8') -cnotcontains [string]$call.resource_id)) {throw 'v3成对实际Draw顶点/实例/资源不符'}
                    if ($case.ContainsKey('paired_workload') -and @('cold','warmup','measure') -ccontains $phase -and @('write_copy','update_subresource') -ccontains [string]$call.operation -and @('1','8') -ccontains [string]$call.resource_id) {
                        $key=$phase+'/'+(Number $call 'iteration')+'/'+$call.resource_id
                        if ($pairedUploads.ContainsKey($key)) {throw 'v3重复资源上传'}
                        $pairedUploads[$key]=Number $call 'size_bytes'
                        if ($call.resource_id -eq '8' -and (Number $call 'offset_bytes') -ne 0) {throw 'v3小合成非零offset'}
                        if ($case['upload_policy'] -ceq 'compatibility_default' -and $call.resource_id -eq '1' -and ((Number $call 'offset_bytes') -ne 0 -or [string]$call.operation -cne 'update_subresource')) {throw 'v3兼容路径未按offset0局部更新'}
                    }
                    foreach ($field in @('resource_id','related_resource_id')) {if ((Number $call $field) -gt 0 -and -not $resourceTable.ContainsKey([string]$call[$field])) {throw ('probe调用引用缺失资源: '+$field)}}
                    $available=Flag $call 'hresult_available';if ($available) {[void](Signed $call 'hresult')} elseif ([string]$call.hresult -ne '') {throw 'probe void API伪造HRESULT'}
                    if (-not (Flag $call 'valid_interval')) {return}
                    $a=Number $call 'start_qpc';$b=Number $call 'end_qpc';if ($frequency -le 0 -or $a -eq 0 -or $b -lt $a) {throw 'probe非法时钟'}
                    $duration=[double]($b-$a)*1000.0/$frequency;if ($phase -eq 'measure' -and ($null -eq $caseSummary['max_measure_call_ms'] -or $duration -gt $caseSummary['max_measure_call_ms'])) {$caseSummary['max_measure_call_ms']=$duration;$caseSummary['max_measure_operation']=$call.operation;$caseSummary['max_measure_site']=$call.site;$caseSummary['max_measure_resource_id']=$call.resource_id;$resource=$resourceTable[[string]$call.resource_id];$caseSummary['max_measure_resource_role']=$null;if ($resource) {$caseSummary['max_measure_resource_role']=$resource.role}};$phaseSums[$phase]+=$duration;$phaseCounts[$phase]++;$phaseIterations[$phase][[string]$call.iteration]=$true
                    $operation=[string]$call.operation;$key=$phase+'/'+$operation
                    if (-not $caseSummary.operations.ContainsKey($key)) {$caseSummary.operations[$key]=@{phase=$phase;operation=$operation;calls=0L;failed=0L;bytes=0L;total_ms=0.0;values=(New-Object 'Collections.Generic.List[double]')}}
                    $g=$caseSummary.operations[$key];$g.calls++;$g.total_ms+=$duration;$g.bytes+=(Number $call 'size_bytes');$g.values.Add($duration);if ($available -and (Signed $call 'hresult') -lt 0) {$g.failed++}
                }
                $rawRows=Csv-Rows (Join-Path $caseDirectory 'calls.csv') @('call_serial','phase','iteration','operation','site','resource_id','related_resource_id','start_qpc','end_qpc','valid_interval','hresult_available','hresult','map_type','map_flags','subresource','offset_bytes','size_bytes','vertex_count','instance_count') $rawAction 4096
                if ($rawRows -ne $result['calls_retained'] -or $totals.validation_issues -gt $before) {throw 'probe raw调用行数/字段不完整'}
                if ($caseSummary.status -eq 'complete' -and ($phaseIterations.measure.Count -ne $list['measured_iterations'] -or $phaseIterations.cold.Count -ne $list['cold_iterations'] -or $phaseIterations.warmup.Count -ne $list['warmup_iterations'])) {throw 'probe raw实际迭代覆盖不足'}
                if ($caseSummary.status -eq 'complete') {
                    # 用raw实际Draw逐轮交叉核验，不把result/definition重复声明当工作量证据。
                    for ($iteration=0;$iteration -lt 6;$iteration++) {$phase='measure';if ($iteration -eq 0) {$phase='cold'};if ($iteration -eq 1) {$phase='warmup'};$key=$phase+'/'+$iteration;$drawCount=0L;if ($rawDrawCounts.ContainsKey($key)) {$drawCount=$rawDrawCounts[$key]};if ($drawCount -ne $case['draws_per_iteration'] -or $gpuDrawCounts[$key] -ne $drawCount) {throw ('probe实际Draw分母与definition/GPU不符: '+$key)}}
                    if ($case.ContainsKey('paired_workload')) {for ($iteration=0;$iteration -lt 6;$iteration++) {$phase='measure';if ($iteration -eq 0) {$phase='cold'};if ($iteration -eq 1) {$phase='warmup'};$key=$phase+'/'+$iteration;if ($pairedUploads[$key+'/1'] -ne $case['write_bytes'] -or $pairedUploads[$key+'/8'] -ne 32) {throw ('v3实际上传字节/阶段不完整: '+$key)}}}
                }
                foreach ($phase in @('cold','warmup','measure','drain')) {if ($phaseCounts[$phase] -gt 0) {$caseSummary[$phase+'_api_sum_ms']=$phaseSums[$phase]}}
                foreach ($g in $caseSummary.operations.Values) {$g['distribution']=Distribution $g.values;$g.Remove('values')}
                if ($caseSummary.status -eq 'complete' -and $null -ne $caseSummary.measure_api_sum_ms -and $phaseCounts.measure -gt 0) {
                    $profile=[string]$case['profile_id'];if (-not $profiles.ContainsKey($profile)) {$profiles[$profile]=@{}};$profiles[$profile][[string]$case['requested_backend']]=@{row=$caseSummary;definition=$case;result=$result}
                    if ($case.ContainsKey('paired_workload')) {$key=[string]$case['requested_backend']+'/'+[string]$case['paired_workload'];$policy=Get-PerfJsonString $case 'upload_policy';if ($uploadWorkloads[$key].ContainsKey($policy)) {throw 'v3重复成对策略'};$uploadWorkloads[$key][$policy]=@{row=$caseSummary;definition=$case;result=$result}}
                }
            } catch {if ($entry['status'] -ne 'timeout' -and $entry['status'] -ne 'termination_unconfirmed') {$caseSummary.status='invalid_result'};$caseSummary.identity_verified=$false;$caseSummary.reason=$_.Exception.Message;$ms.status='partial';Add-Issue ($id+': '+$caseSummary.reason)}
        }
        foreach ($id in $definitions.Keys) {if (-not $seen.ContainsKey($id)) {$ms.status='partial';Add-Issue ('matrix缺少父case状态: '+$id)}}
        foreach ($profile in $profiles.Keys) {
            $pair=$profiles[$profile];if (-not $pair.ContainsKey('hardware') -or -not $pair.ContainsKey('warp')) {continue};$hardware=$pair.hardware;$warp=$pair.warp;$comparable=$true
            foreach ($field in @('resource_bytes','write_bytes','draws_per_iteration','width','height','update_method','constant_write_method')) {if ([string]$hardware.definition[$field] -cne [string]$warp.definition[$field]) {$comparable=$false}}
            if ($hardware.definition['draws_per_iteration'] -gt 0) {foreach ($field in @('vertex_fnv1a64','pixel_fnv1a64')) {if ([string]$hardware.result['shader'][$field] -cne [string]$warp.result['shader'][$field]) {$comparable=$false}}}
            if ($comparable -and $warp.row.measure_api_sum_ms -gt 0) {
                $ratio=[double]$hardware.row.measure_api_sum_ms/$warp.row.measure_api_sum_ms;$hardware.row.hardware_to_warp_measure_ratio=$ratio;$warp.row.hardware_to_warp_measure_ratio=$ratio
                [void]$ms.pairs.Add(@{profile_id=$profile;hardware_measure_api_sum_ms=$hardware.row.measure_api_sum_ms;warp_measure_api_sum_ms=$warp.row.measure_api_sum_ms;hardware_to_warp_ratio=$ratio;comparison_scope='four_measured_iterations_CPU_leaf_API_intervals_not_GPU_busy';reason='同profile大小/写入量/迭代与shader身份匹配；冷轮/warmup另列'})
            }
        }
        foreach ($key in ($uploadWorkloads.Keys | Sort-Object)) {
            $pair=$uploadWorkloads[$key];$parts=$key.Split('/');$row=@{requested_backend=$parts[0];paired_workload=$parts[1];status='unavailable';reason='缺少完整且身份验证成功的两侧测量';dynamic_measure_api_sum_ms=$null;default_measure_api_sum_ms=$null;dynamic_to_default_cpu_ratio=$null;dynamic_measure_gpu_interval_ms=$null;default_measure_gpu_interval_ms=$null;dynamic_drain_ms=$null;default_drain_ms=$null;cpu_lower_policy=$null;comparison_scope='four_measured_iterations_CPU_leaf_API_only_independent_offscreen_contract_not_full_product_AB'}
            if ($pair.ContainsKey('optimized_dynamic') -and $pair.ContainsKey('compatibility_default')) {
                $dynamic=$pair.optimized_dynamic;$compat=$pair.compatibility_default;$comparable=$true
                foreach ($field in @('resource_bytes','write_bytes','draws_per_iteration','width','height','constant_write_method','composite_resource_bytes','composite_write_bytes','composite_update_method','workload_contract')) {if ([string]$dynamic.definition[$field] -cne [string]$compat.definition[$field]) {$comparable=$false}}
                foreach ($field in @('vertex_resource_id','pixel_resource_id','vertex_bytes','pixel_bytes','vertex_fnv1a64','pixel_fnv1a64')) {if ([string]$dynamic.result['shader'][$field] -cne [string]$compat.result['shader'][$field]) {$comparable=$false}}
                foreach ($field in @('available','vendor_id','device_id','subsystem_id','revision','driver_version_available','driver_version')) {if ([string]$dynamic.result['adapter'][$field] -cne [string]$compat.result['adapter'][$field]) {$comparable=$false}}
                if ($dynamic.result['adapter']['available'] -ne $true -or $compat.result['adapter']['available'] -ne $true) {$comparable=$false}
                if ($comparable -and $compat.row.measure_api_sum_ms -gt 0) {
                    $row.status='comparable';$row.reason='同backend/adapter/shader/工作量，小合成两侧均256B；比值只代表CPU调用区间，不裁定整体流畅度'
                    $row.dynamic_measure_api_sum_ms=$dynamic.row.measure_api_sum_ms;$row.default_measure_api_sum_ms=$compat.row.measure_api_sum_ms;$row.dynamic_to_default_cpu_ratio=[double]$dynamic.row.measure_api_sum_ms/$compat.row.measure_api_sum_ms
                    $row.dynamic_measure_gpu_interval_ms=$dynamic.row.measure_gpu_interval_sum_ms;$row.default_measure_gpu_interval_ms=$compat.row.measure_gpu_interval_sum_ms;$row.dynamic_drain_ms=$dynamic.row.drain_api_sum_ms;$row.default_drain_ms=$compat.row.drain_api_sum_ms
                    $row.cpu_lower_policy='equal';if ($row.dynamic_to_default_cpu_ratio -gt 1) {$row.cpu_lower_policy='compatibility_default'};if ($row.dynamic_to_default_cpu_ratio -lt 1) {$row.cpu_lower_policy='optimized_dynamic'}
                } else {$row.reason='两侧adapter/shader/资源/工作量不匹配，或DEFAULT时间不可用于比值'}
            }
            [void]$ms.upload_pairs.Add($row)
        }
    } catch {$ms.status='partial';$ms.reason=$_.Exception.Message;Add-Issue $ms.reason}
    finally {Save-AnalysisCsv (Join-Path $Root 'resource-probe-comparison.csv') @('case_id','profile_id','requested_backend','status','reason','identity_verified','resource_bytes','write_bytes','draws_per_iteration','update_method','constant_write_method','paired_workload','upload_policy','effective_upload_policy','cold_api_sum_ms','warmup_api_sum_ms','measure_api_sum_ms','drain_api_sum_ms','thread_cpu_ms','process_cpu_ms','max_measure_call_ms','max_measure_operation','max_measure_site','max_measure_resource_id','max_measure_resource_role','gpu_status','gpu_ready_draw_samples','gpu_ready_samples','gpu_nonready_samples','gpu_evidence_reason','hardware_to_warp_measure_ratio') $csvRows
        Save-AnalysisCsv (Join-Path $Root 'resource-upload-pairs.csv') @('requested_backend','paired_workload','status','reason','dynamic_measure_api_sum_ms','default_measure_api_sum_ms','dynamic_to_default_cpu_ratio','cpu_lower_policy','dynamic_measure_gpu_interval_ms','default_measure_gpu_interval_ms','dynamic_drain_ms','default_drain_ms','comparison_scope') $ms.upload_pairs
    }
    return $ms
}

function Append-ResourceMatrixReport($Builder,$Matrix) {
    [void]$Builder.AppendLine('')
    if ($Matrix.upload_pairs.Count -gt 0) {
        [void]$Builder.AppendLine('v3 优化普通上传 / 兼容上传成对结果（两侧均使用256B独立合成资源）：')
        [void]$Builder.AppendLine('')
        [void]$Builder.AppendLine('| backend / 工作量 | 状态 | dynamic CPU ms | DEFAULT CPU ms | dynamic/DEFAULT | dynamic GPU区间 ms | DEFAULT GPU区间 ms | dynamic drain ms | DEFAULT drain ms |')
        [void]$Builder.AppendLine('|---|---|---:|---:|---:|---:|---:|---:|---:|')
        foreach ($pair in $Matrix.upload_pairs) {[void]$Builder.AppendLine('| '+$pair.requested_backend+' / '+$pair.paired_workload+' | '+$pair.status+' | '+(Display-Number $pair.dynamic_measure_api_sum_ms)+' | '+(Display-Number $pair.default_measure_api_sum_ms)+' | '+(Display-Number $pair.dynamic_to_default_cpu_ratio)+' | '+(Display-Number $pair.dynamic_measure_gpu_interval_ms)+' | '+(Display-Number $pair.default_measure_gpu_interval_ms)+' | '+(Display-Number $pair.dynamic_drain_ms)+' | '+(Display-Number $pair.default_drain_ms)+' |')}
        [void]$Builder.AppendLine('')
        [void]$Builder.AppendLine('数值为4个measure迭代合计；比值>1仅说明DEFAULT的CPU叶调用提交更快。GPU区间含CPU提交空隙，缺样不填0，冷轮/预热/drain另列。两侧独立离屏实现301/302 shader合同，不是完整Host/RTS/呈现回放；最终是否保留兼容策略仍需同一设备开/关兼容并重启后的真实产品A/B采集。不可比原因及drain见resource-upload-pairs.csv。')
        [void]$Builder.AppendLine('')
    }
    [void]$Builder.AppendLine('独立矩阵可比较数值（CPU leaf API 区间合计，冷轮/warmup 与 drain 分开）：')
    [void]$Builder.AppendLine('')
    [void]$Builder.AppendLine('| 固定 profile | HW measure ms | WARP measure ms | HW/WARP |')
    [void]$Builder.AppendLine('|---|---:|---:|---:|')
    foreach ($pair in $Matrix.pairs) {[void]$Builder.AppendLine('| '+$pair.profile_id+' | '+(Display-Number $pair.hardware_measure_api_sum_ms)+' | '+(Display-Number $pair.warp_measure_api_sum_ms)+' | '+(Display-Number $pair.hardware_to_warp_ratio)+' |')}
    if ($Matrix.pairs.Count -eq 0) {[void]$Builder.AppendLine('| 没有满足身份/工作量/完整计量的成对结果 | 不可用 | 不可用 | 不可用 |')}
    [void]$Builder.AppendLine('')
    [void]$Builder.AppendLine('| Case | 状态 | 冷轮 ms | warmup ms | measure ms | 最长 measure 单调用 ms | 操作/位置/资源角色 | drain ms | GPU ready Draw/全部 ready |')
    [void]$Builder.AppendLine('|---|---|---:|---:|---:|---:|---|---:|---|')
    foreach ($case in $Matrix.cases) {
        $gpu='不可用';if ($case.gpu_coverage) {$gpu=$case.gpu_coverage.ready_draw_samples.ToString()+'/'+$case.gpu_coverage.ready_samples}
        $operation=[string]$case.max_measure_operation;if ($case.max_measure_site) {$operation+=' @ '+$case.max_measure_site};if ($case.max_measure_resource_role) {$operation+=' / '+$case.max_measure_resource_role}
        [void]$Builder.AppendLine('| '+$case.case_id+' | '+$case.status+' | '+(Display-Number $case.cold_api_sum_ms)+' | '+(Display-Number $case.warmup_api_sum_ms)+' | '+(Display-Number $case.measure_api_sum_ms)+' | '+(Display-Number $case.max_measure_call_ms)+' | '+$operation+' | '+(Display-Number $case.drain_api_sum_ms)+' | '+$gpu+' |')
    }
    [void]$Builder.AppendLine('')
    [void]$Builder.AppendLine('矩阵 GPU 只把实际 Draw、ready、有效频率/单调端点、完整 marker 的行列为 Draw 证据。CPU-only 的 not_started 合法且没有 GPU 耗时；clear/copy/readback 的 ready 窗口没有 Draw，也不能作为 shader 证据。query_failed/pending/disjoint/缺失保持不可用，逐 case 状态分母及区间分布在 summary.json/resource_matrix/cases/*/gpu_coverage。矩阵专有 Flush/有界 drain 已单列，它们不代表生产路径或纯 shader 忙时。')
    foreach ($case in $Matrix.cases) {
        if ($case.status -ne 'complete') {[void]$Builder.AppendLine('- '+$case.case_id+'：'+$case.status+'；'+$case.reason)}
        elseif ($case.gpu_coverage -and $case.gpu_coverage.ready_draw_samples -eq 0) {[void]$Builder.AppendLine('- '+$case.case_id+' GPU：'+$case.gpu_coverage.evidence_reason)}
    }
    foreach ($issue in $Matrix.issues) {[void]$Builder.AppendLine('- 矩阵原始协议校验：'+$issue)}
}

# 包 5 的四个文件由最终进程导出，每轮一份；Host 换代不会重置 UI3 或事件序号。
$uiClients=@('Bar','StartupPreview','PptBottomLeft','PptBottomRight','PptMiddleLeft','PptMiddleRight','Settings')
$uiStages=@('wake_ms','display_ms','layout_ms','animation_ms','lighting_ms','dirty_ms','resources_ms','present_lock_ms','draw_ms','get_dc_ms','ulw_ms','release_dc_ms','end_draw_ms')
$uiStageLabels=@('唤醒与快照','显示切换','目标与布局','动画推进与派生布局','光影与需求','脏区与准备','资源准备','呈现锁','绘制','GetDC','ULW','ReleaseDC','EndDraw')
$uiMeasures=@('work_ms','active_interval_ms','commit_interval_ms','raw_dt_ms','used_dt_ms')+$uiStages

function New-UiMeasures($Names) {
    $lists=@{}
    foreach ($name in $Names) { $lists[$name]=New-Object 'Collections.Generic.List[double]' }
    return $lists
}
function Measure-UiLists($Lists) {
    $result=@{}
    foreach ($name in $Lists.Keys) { $result[$name]=Distribution $Lists[$name] }
    return $result
}
function Read-JointSession($Joint) {
    $record=Read-PerfJson (Join-Path $CaptureRoot 'diagnostic-session.json')
    [void](Get-PerfJsonInteger $record 'schema_version' 1 1)
    if (-not $captureIdentityVerified -or (Get-PerfJsonString $record 'session_id') -cne $launch['session_id'] -or
        (Get-PerfJsonInteger $record 'pid' 1 2147483647) -ne $launch['final_pid']) { throw '诊断会话与最终进程身份不符或不可验证' }
    $frequency=Get-PerfJsonInteger $record 'qpc_frequency' 1
    $window=Get-PerfJsonInteger $record 'clock_uncertainty_qpc'
    foreach ($item in $hosts) {
        if (-not $item.session -or $item.session['qpc_frequency'] -ne $frequency) { throw ('诊断时钟与 '+$item.host+' 的 QPC 频率不符') }
    }
    $fps=Get-PerfJsonInteger $record 'ui_fps' 1
    if ($record.ContainsKey('unverified_commits') -and (Get-PerfJsonInteger $record 'unverified_commits') -gt 0) { Add-Issue '存在未证实的主栏提交' }
    if ($record['ui_available'] -isnot [bool]) { throw 'ui_available 必须为布尔值' }
    if (-not $record['ui_available']) { Add-Issue 'UI3 原始采样不可用' }
    foreach ($kind in @('callbacks','batches','events')) {
        $capacity=32768; if ($kind -eq 'events') { $capacity=16384 }
        $seen=Get-PerfJsonInteger $record ($kind+'_seen')
        $kept=Get-PerfJsonInteger $record ($kind+'_retained') 0 $capacity
        $lost=Get-PerfJsonInteger $record ($kind+'_dropped')
        if ($seen-$kept -ne $lost) { Add-Issue ($kind+' 计数不符，seen ≠ retained + dropped') }
        if ($lost -gt 0) { Add-Issue ($kind+' 掉样 '+$lost+'，只分析保留前缀') }
        if ($kept -eq 0 -and $kind -ne 'events') { Add-Issue ($kind+' 未保留有效 UI3 证据') }
        if ($kept -and $kind -ne 'events' -and -not $record['ui_available']) { throw 'UI3 不可用但声明了保留样本' }
    }
    foreach ($field in @('invalid_callbacks','invalid_batches','invalid_commits')) {
        $invalid=Get-PerfJsonInteger $record $field
        if ($invalid -gt 0) { Add-Issue ($field+'='+$invalid+'，存在非法 UI3 时间或提交') }
    }
    $Joint.session=$record; $Joint.clock_uncertainty_ms=1000.0*$window/$frequency; $Joint.budget_ms=1000.0/$fps
    $Joint.batches_at_30_fps=0; $Joint.batches_at_60_fps=0
}

function Read-JointEvents($Joint,$Requests) {
    $columns='id,qpc,event,related,tool,workspace,tile_x,tile_y,items' -split ','
    $kinds=@('stroke','fold_draw','fold_erase','fold_skip','correction_begin','correction_applied','correction_failed','correction_deferred','tile_pool','tile_replay','tile_single','tile_fallback')
    $events=@{last_id=0L;valid=0L;counts=@{};tools=@{};workspaces=@{}}
    foreach ($kind in $kinds) { $events.counts[$kind]=0L }
    $Joint.events=$events
    $begins=@{}; $strokes=@{}; $scale=1000.0/$Joint.session['qpc_frequency']
    $correction=@{multi_tiles=0;linked_multi_tiles=0;unlinked_tiles=0;max_contributors=0;max_slice=0;applied_with_multi_tiles=0;applied_with_pool=0;applied_with_replay=0;missing_result=0;examples=(New-Object Collections.ArrayList)}
    $Joint.correction=$correction
    $elapsed=New-Object 'Collections.Generic.List[double]'
    $action={param($row)
        if ($null -eq $row) { return }
        foreach ($field in @('id','qpc','related','tool','workspace','items')) { $row[$field]=Number $row $field }
        $x=Signed $row 'tile_x'; $y=Signed $row 'tile_y'; $kind=$row.event
        if ($row.id -le $events.last_id -or $row.qpc -eq 0 -or $kinds -cnotcontains $kind) { throw '事件序号、时刻或类型非法' }
        $events.last_id=$row.id
        $tile=$kind.StartsWith('tile_')
        if (($kind -ne 'stroke' -and -not $kind.StartsWith('fold_') -and ($row.tool -or $row.workspace)) -or (-not $tile -and ($x -or $y)) -or
            (-not $tile -and $kind -ne 'correction_begin' -and $row.items)) { throw '事件含不适用的非零字段' }
        if ($kind -eq 'stroke') {
            if ($row.related -or $row.tool -gt 3 -or $row.workspace -gt 2) { throw '起笔来源、工具或工作区非法' }
            $strokes[$row.id]=$row; Count-Key $events.tools $row.tool; Count-Key $events.workspaces $row.workspace
        } elseif ($kind.StartsWith('fold_')) {
            $stroke=$strokes[$row.related]
            if (-not $stroke -or $row.qpc -lt $stroke.qpc) { throw '收起决策缺少对应起笔、重复或时间逆序' }
            if (($row.tool -or $row.workspace) -and ($stroke.tool -ne $row.tool -or $stroke.workspace -ne $row.workspace)) { throw '收起决策与起笔类别或工作区不符' }
            $strokes.Remove($row.related)
            if ($kind -ne 'fold_skip') {
                [void]$Requests.Add(@{id=$row.id;stroke_id=$row.related;stroke_qpc=$stroke.qpc;tool=$stroke.tool;workspace=$stroke.workspace;qpc=$row.qpc;event=$kind})
            }
        } elseif ($kind -eq 'correction_begin') {
            if ($row.related) { throw '纠正起点不能引用其他事件' }
            $begins[$row.id]=@{id=$row.id;qpc=$row.qpc;sources=$row.items;result=$null;multi_tiles=0;pool_tiles=0;tile=$null;max_slice=0}
        } else {
            $begin=$begins[$row.related]
            if ((-not $tile -or $row.related) -and (-not $begin -or $row.qpc -lt $begin.qpc)) { throw '纠正结果或瓦片引用无效、时间逆序' }
            if ($begin -and $begin.result) { throw '纠正结束后出现重复结果或关联瓦片' }
            if (-not $tile) {
                $begin.result=$kind
                if ($kind -eq 'correction_applied') { $elapsed.Add(($row.qpc-$begin.qpc)*$scale) }
            } elseif ($kind -eq 'tile_replay') {
                # replay 的 items 是从 1 起的切片序数，不能用作瓦片贡献数或累计到瓦片数。
                if ($row.items -lt 1 -or $row.items -gt 32) { throw '整组回放的切片序数应为 1 至 32' }
                if ($row.items -gt $correction.max_slice) { $correction.max_slice=$row.items }
                if ($begin -and $row.items -gt $begin.max_slice) { $begin.max_slice=$row.items }
            } else {
                if (($kind -eq 'tile_single' -and $row.items -ne 1) -or ($kind -ne 'tile_single' -and $row.items -lt 2)) { throw '瓦片路径与贡献数不符' }
                if (-not $begin) { $correction.unlinked_tiles++ }
                if ($row.items -gt $correction.max_contributors) { $correction.max_contributors=$row.items }
                if ($row.items -gt 1) {
                    $correction.multi_tiles++
                    if ($begin) {
                        $correction.linked_multi_tiles++; $begin.multi_tiles++
                        if ($kind -eq 'tile_pool') { $begin.pool_tiles++ }
                        if (-not $begin.tile -or $row.items -gt $begin.tile.items) { $begin.tile=@{x=$x;y=$y;path=$kind;items=$row.items} }
                    }
                }
            }
        }
        $events.counts[$kind]++; $events.valid++
    }
    $events.rows=Csv-Rows (Join-Path $CaptureRoot 'diagnostic-events.csv') $columns $action 16384
    if ($events.rows -ne $Joint.session['events_retained']) { Add-Issue 'diagnostic-events.csv 行数与 retained 不符' }
    $events.missing_decision=$strokes.Count
    if ($strokes.Count) { Add-Issue ('起笔缺少收起决策 '+$strokes.Count+' 次，不能按策略跳过统计') }
    foreach ($begin in $begins.Values) {
        if (-not $begin.result) { $correction.missing_result++ }
        if ($begin.result -eq 'correction_applied') {
            if ($begin.multi_tiles) { $correction.applied_with_multi_tiles++ }
            if ($begin.pool_tiles) { $correction.applied_with_pool++ }
            if ($begin.max_slice) { $correction.applied_with_replay++ }
        }
        Keep-Slowest $correction.examples $begin 'multi_tiles' 8
    }
    if ($correction.missing_result) { Add-Issue ('纠正结果缺失 '+$correction.missing_result+' 次') }
    if ($events.counts.correction_failed) { Add-Issue ('纠正明确失败 '+$events.counts.correction_failed+' 次') }
    $correction.applied_elapsed=Distribution $elapsed
}

function Read-UiBatches($Joint,$Batches) {
    $ui=@{clients=@{};valid_batches=0;valid_callbacks=0;device_lost=0;recovery=0;unverified=0;invalid=0;failed=0;last_batch=0L;last_serial=0L;last_end=0L}
    $Joint.ui3=$ui; $times=New-Object 'Collections.Generic.List[double]'
    $scale=1000.0/$Joint.session['qpc_frequency']
    $batchFields='batch,start_qpc,end_qpc,valid,work,executed,device_lost,recovery,target_fps' -split ','
    $action={param($row)
        if ($null -eq $row) { return }
        $integer=0L
        foreach ($field in $batchFields) {
            if (-not [long]::TryParse($row[$field],[Globalization.NumberStyles]::None,[Globalization.CultureInfo]::InvariantCulture,[ref]$integer)) { throw ('非负整数非法 '+$field) }
            $row[$field]=$integer
        }
        if ($row.valid -ne 1 -or $row.device_lost -gt 1 -or $row.recovery -gt 1 -or $row.batch -le $ui.last_batch -or $row.start_qpc -eq 0 -or $row.start_qpc -lt $ui.last_end -or $row.end_qpc -lt $row.start_qpc) { throw '批次序号、时序或有效性非法' }
        if ($row.work -gt 127 -or ($row.work -band $row.executed) -ne $row.executed) { throw '批次客户端掩码非法' }
        if ($row.target_fps -eq 30) { $Joint.batches_at_30_fps++ }
        elseif ($row.target_fps -eq 60) { $Joint.batches_at_60_fps++ }
        else { throw '批次帧率非法' }
        if ($row.executed) { $Batches[$row.batch]=@{start=$row.start_qpc;end=$row.end_qpc;remaining=$row.executed;fps=$row.target_fps} }
        $ui.device_lost+=$row.device_lost; $ui.recovery+=$row.recovery
        $ui.last_batch=$row.batch; $ui.last_end=$row.end_qpc; $ui.valid_batches++; $times.Add(($row.end_qpc-$row.start_qpc)*$scale)
    }
    $ui.batch_rows=Csv-Rows (Join-Path $CaptureRoot 'ui3-batches.csv') $batchFields $action 32768
    if ($ui.batch_rows -ne $Joint.session['batches_retained']) { Add-Issue 'ui3-batches.csv 行数与 retained 不符' }
    # 不用退出瞬间的设置反推整轮节拍，各帧按所属调度批次的实际目标解释。
    if ($Joint.batches_at_30_fps -and $Joint.batches_at_60_fps) { $Joint.budget_ms=$null }
    elseif ($Joint.batches_at_30_fps) { $Joint.budget_ms=1000.0/30 }
    elseif ($Joint.batches_at_60_fps) { $Joint.budget_ms=1000.0/60 }
    $ui.batch_work=Distribution $times; $ui.last_end=0L
}

# 每个 Host 的 Draw3 工作帧及 Bar 回调均按时序前进。相邻窗口最多共享一个回调，
# 不对每个 UI 样本重新遍历整轮 Draw3，更不把帧末 deadline/idle 等待当作同时绘制。
function Measure-FoldOverlap($Sample,$From,$To,$Window,[string]$Cursor) {
    $peak=$null; $overlaps=0; $draws=0; $edge=0
    foreach ($sequence in $drawSequences.Values) {
        $frames=$sequence.frames
        while ($sequence[$Cursor] -lt $frames.Count -and $frames[$sequence[$Cursor]].end -le $From) { $sequence[$Cursor]++ }
        for ($j=$sequence[$Cursor]; $j -lt $frames.Count -and $To -gt $From; $j++) {
            $candidate=$frames[$j]
            if ($candidate.start -ge $To) { break }
            if ($candidate.end -le $candidate.start) { continue }
            if ($candidate.end-$From -le $Window -or $To-$candidate.start -le $Window) { $edge++; continue }
            $overlaps++
            if ($candidate.draw_calls -gt 0) { $draws++ }
            if (-not $peak -or $candidate.work_ms -gt $peak.work_ms) { $peak=$candidate }
        }
    }
    $Sample.overlap_frames=$overlaps; $Sample.draw_frames=$draws; $Sample.uncertain_edges=$edge
    if ($peak) {
        $Sample.draw3=@{host=$peak.host;serial=$peak.serial;work_ms=$peak.work_ms;draw_calls=$peak.draw_calls;owner_cpu_ms=$peak.thread_cpu_ms;
            geometry_ms=$peak.entry.geometry_ms;upload_map_ms=$peak.entry.upload_map_ms;draw_submit_ms=$peak.entry.draw_submit_ms;
            present_ms=$peak.entry.present_ms;ulw_map_ms=$peak.entry.ulw_map_ms;present_succeeded=$peak.success}
    }
}

function Add-FoldCallback($Row,$Previous,$Linked,$SameCommit) {
    # 只有真实 Bar 成功戳能结束等待。新请求取代旧请求；跨段、目标反转或坏戳后不借后来的提交补证。
    $cutoff=$Row.end_qpc; if ($Row.commit_status -eq 2) { $cutoff=$Row.commit_qpc }
    while ($pending.next -lt $orderedRequests.Length -and $orderedRequests[$pending.next].qpc -le $cutoff) {
        $pending.current=$orderedRequests[$pending.next]; $pending.next++; $pending.segment=$null
    }
    $request=$pending.current
    if ($request) {
        if ($pending.segment -and (-not $Linked -or -not $Row.folded)) { $pending.current=$null }
        elseif ($Row.folded) {
            $pending.segment=$Row.segment
            if ($Row.commit_status -ne 0) {
                if ($Row.commit_status -eq 2) {
                    if ($Row.commit_qpc-$request.qpc -le $window -or $Row.start_qpc -lt $request.qpc) { $fold.ambiguous++ }
                    else {
                        $request.first_commit_qpc=$Row.commit_qpc; $request.serial=$Row.serial
                        $request.request_to_commit_ms=($Row.commit_qpc-$request.qpc)*$scale
                        $request.stroke_to_commit_ms=($Row.commit_qpc-$request.stroke_qpc)*$scale
                        $foldTimes.request_to_commit_ms.Add($request.request_to_commit_ms)
                        $foldTimes.stroke_to_commit_ms.Add($request.stroke_to_commit_ms)
                        Measure-FoldOverlap $request $request.qpc $Row.commit_qpc $window 'request'
                        if ($request.draw_frames) { $fold.requests_with_draw++ }
                        Keep-Slowest $fold.first_commits $request 'stroke_to_commit_ms' 8
                        $fold.matched++
                    }
                }
                $pending.current=$null
            }
        } elseif ($Row.start_qpc -ge $request.qpc -and $Row.result -eq 0) { $pending.current=$null }
    }
    # 手动收起、外部点击也能触发相同动画。只沿同段连续活跃帧延续已观察的起笔请求。
    if (-not $Linked -or -not $Row.folded -or -not $Row.fold_active) { $pending.trigger=$null }
    if (-not $Row.folded -or -not $Row.fold_active) { return }
    if ($request -and $Row.start_qpc-$request.qpc -gt $window) { $pending.trigger=$request }
    if ($pending.trigger) { $fold.trigger_frames++ }
    $fold.active_frames++; $foldTimes.work_ms.Add($Row.work_ms)
    if ($Row.attempted) { $fold.attempted++ }; if ($Row.failed) { $fold.failed++ }; if ($Row.deferred) { $fold.deferred++ }
    $from=$Row.start_qpc; $interval=$null; $commitGap=$null; $outside=$null
    if ($Linked -and $Previous.folded -and $Previous.fold_active) {
        $from=$Previous.start_qpc; $interval=($Row.start_qpc-$from)*$scale
        $outside=($Row.start_qpc-$Previous.end_qpc)*$scale
        $foldTimes.active_interval_ms.Add($interval); $foldTimes.between_callbacks_ms.Add($outside)
        if ($Row.raw_dt_ms -gt 0) { $foldTimes.raw_dt_ms.Add($Row.raw_dt_ms) }
        if ($interval -gt (1000.0/$Row.target_fps)) { $fold.over_budget++ }
        if ($interval -ge 50) { $fold.long_intervals++ }
    }
    if ($Row.animated) { $foldTimes.used_dt_ms.Add($Row.used_dt_ms) }
    if ($Row.commit_status -eq 2) {
        $fold.commits++
        if ($SameCommit -and $Previous.fold_commit) {
            $commitGap=($Row.commit_qpc-$Row.previous_commit_qpc)*$scale; $foldTimes.commit_interval_ms.Add($commitGap)
        }
    }
    $sample=@{request_id=$pending.trigger.id;trigger=$pending.trigger.event;target_fps=$Row.target_fps;batch=$Row.batch;serial=$Row.serial;segment=$Row.segment;start_qpc=$Row.start_qpc;end_qpc=$Row.end_qpc;commit_status=$Row.commit_status;
        width=$Row.bar_width;opacity=$Row.bar_opacity;interval_ms=$interval;between_callbacks_ms=$outside;commit_interval_ms=$commitGap;work_ms=$Row.work_ms;
        peak_ms=[Math]::Max($Row.work_ms,[Math]::Max([double]$interval,[double]$commitGap));stage=$null;stage_ms=$null}
    foreach ($name in $uiStages) {
        if ($Row[$name] -gt 0) {
            $foldTimes[$name].Add($Row[$name])
            if ($Row[$name] -gt $sample.stage_ms) { $sample.stage=$name; $sample.stage_ms=$Row[$name] }
        }
    }
    Measure-FoldOverlap $sample $from $Row.end_qpc $window 'animation'
    if ($sample.overlap_frames) { $fold.overlap_frames++ }
    if ($sample.draw_frames) { $fold.with_draw++ }
    if ($sample.uncertain_edges) { $fold.uncertain_frames++ }
    if ($sample.peak_ms -ge 50) {
        $fold.slow_frames++
        if ($pending.trigger) { $fold.trigger_slow++ }
        if ($sample.draw_frames) { $fold.slow_with_draw++ }
        if ($sample.draw3 -and $sample.draw3.work_ms -ge 50) { $fold.slow_with_long_work++ }
    }
    Keep-Slowest $fold.slowest $sample 'peak_ms' 8
}

function Read-UiFrames($Joint,$Batches,$Requests) {
    $ui=$Joint.ui3; $scale=1000.0/$Joint.session['qpc_frequency']; $window=$Joint.session['clock_uncertainty_qpc']
    $byClient=@{}; $previous=@{}
    $fold=@{requests=$Requests.Count;matched=0;ambiguous=0;requests_with_draw=0;trigger_frames=0;trigger_slow=0;active_frames=0;attempted=0;failed=0;deferred=0;commits=0;over_budget=0;long_intervals=0;
        overlap_frames=0;with_draw=0;uncertain_frames=0;slow_frames=0;slow_with_draw=0;slow_with_long_work=0;
        first_commits=(New-Object Collections.ArrayList);slowest=(New-Object Collections.ArrayList)}
    $Joint.fold=$fold
    $foldTimes=New-UiMeasures ($uiMeasures+@('stroke_to_request_ms','request_to_commit_ms','stroke_to_commit_ms','between_callbacks_ms'))
    foreach ($r in $Requests) { $foldTimes.stroke_to_request_ms.Add(($r.qpc-$r.stroke_qpc)*$scale) }
    $orderedRequests=@($Requests | Sort-Object -Property @{Expression={$_.qpc}},@{Expression={$_.id}})
    $pending=@{next=0;current=$null;segment=$null;trigger=$null}
    $integers='batch,serial,epoch,segment,result,start_qpc,end_qpc,previous_qpc,commit_status,commit_qpc,previous_commit_qpc,light_slices,light_misses,light_creates,light_failures' -split ','
    $flags='valid,attempted,committed,failed,deferred,animated,folded,fold_active' -split ','
    $reals=@('bar_width','bar_opacity','raw_dt_ms','used_dt_ms')+$uiStages
    $action={param($row)
        if ($null -eq $row) { $previous.Clear(); $pending.current=$null; return }
        # 大批量数值在行内解析，避免对每个单元格创建一次 PowerShell 函数调用。
        $integer=0L; $real=0.0
        foreach ($field in $integers) {
            if (-not [long]::TryParse($row[$field],[Globalization.NumberStyles]::None,[Globalization.CultureInfo]::InvariantCulture,[ref]$integer)) { throw ('非负整数非法 '+$field) }
            $row[$field]=$integer
        }
        foreach ($field in $flags) {
            if ($row[$field] -ne '0' -and $row[$field] -ne '1') { throw ('布尔非法 '+$field) }
            $row[$field]=($row[$field] -eq '1')
        }
        foreach ($field in $reals) {
            if (-not [double]::TryParse($row[$field],[Globalization.NumberStyles]::Float,[Globalization.CultureInfo]::InvariantCulture,[ref]$real) -or
                [double]::IsNaN($real) -or $real -lt 0 -or $real -gt 1e22) { throw ('阶段耗时或动画数值非法 '+$field) }
            $row[$field]=$real
        }
        $name=$row.client; $clientIndex=[Array]::IndexOf($uiClients,$name); $bar=$name -ceq 'Bar'
        if ($clientIndex -lt 0 -or @('hardware','warp') -cnotcontains $row.backend -or $row.result -gt 4 -or $row.commit_status -gt 3) { throw '客户端、后端或结果非法' }
        if (-not $row.valid -or $row.serial -le $ui.last_serial -or -not $row.segment -or -not $row.epoch -or -not $row.start_qpc -or
            $row.start_qpc -lt $ui.last_end -or $row.end_qpc -lt $row.start_qpc) { throw '回调身份、时序或有效性非法' }
        $batch=$Batches[$row.batch]; $bit=[long][Math]::Pow(2,$clientIndex)
        if (-not $batch -or -not ($batch.remaining -band $bit) -or $row.start_qpc -lt $batch.start -or $row.end_qpc -gt $batch.end) { throw '回调缺少对应批次、重复执行或超出批次时间' }
        $row.target_fps=$batch.fps
        $batch.remaining-=$bit
        if (-not $batch.remaining) { $Batches.Remove($row.batch) }
        if (-not $bar -and ($row.commit_status -or $row.previous_commit_qpc -or $row.fold_active -or $row.folded)) { throw '非主栏回调携带主栏证据' }
        if ($row.commit_status -eq 2) {
            if (-not $row.attempted -or -not $row.committed -or $row.failed -or $row.deferred -or $row.result -eq 3 -or
                $row.commit_qpc -lt $row.start_qpc -or $row.commit_qpc -gt $row.end_qpc) { throw '主栏成功提交缺少有效事务或真实时间戳' }
        } elseif ($row.commit_status -eq 3) { $ui.invalid++ }
        elseif ($row.commit_status -eq 1) { $ui.unverified++ }
        elseif ($row.commit_qpc -or ($bar -and $row.committed)) { throw '无主栏提交却存在成功标志或时间戳' }
        $prev=$previous[$name]
        $linked=$prev -and $prev.segment -eq $row.segment -and $prev.epoch -eq $row.epoch -and ($prev.result -eq 1 -or $prev.result -eq 2)
        $expected=0L; $trueStamp=0L
        if ($linked) { $expected=$prev.start_qpc; $trueStamp=$prev.true_stamp }
        if ($row.previous_qpc -ne $expected -or $row.previous_commit_qpc -ne $trueStamp) { throw '活动回调或真实提交前戳与客户端、活动段、设备代次不符' }
        $sameCommit=$trueStamp -gt 0 -and $row.commit_status -eq 2
        if (-not $ui.clients.ContainsKey($name)) {
            $ui.clients[$name]=@{callbacks=0;idle=0;continued=0;retry=0;device_lost=0;stop=0;attempted=0;committed=0;failed=0;deferred=0;animated=0;
                light_slices=0L;light_misses=0L;light_creates=0L;light_failures=0L;hardware=0;warp=0;slow=0;long_intervals=0;true_commits=0;first_qpc=$row.start_qpc}
            $byClient[$name]=New-UiMeasures $uiMeasures
        }
        $client=$ui.clients[$name]; $times=$byClient[$name]; $client.callbacks++; $client.last_qpc=$row.end_qpc
        $client[$row.backend]++; $client[@('idle','continued','retry','device_lost','stop')[$row.result]]++
        foreach ($field in @('attempted','committed','failed','deferred','animated')) { if ($row[$field]) { $client[$field]++ } }
        foreach ($field in @('light_slices','light_misses','light_creates','light_failures')) { $client[$field]+=$row[$field] }
        $row.work_ms=($row.end_qpc-$row.start_qpc)*$scale; $times.work_ms.Add($row.work_ms)
        if ($row.work_ms -ge 50) { $client.slow++ }
        if ($linked) {
            $gap=($row.start_qpc-$expected)*$scale; $times.active_interval_ms.Add($gap)
            if ($gap -ge 50) { $client.long_intervals++ }
            if ($row.raw_dt_ms -gt 0) { $times.raw_dt_ms.Add($row.raw_dt_ms) }
        }
        if ($row.animated) { $times.used_dt_ms.Add($row.used_dt_ms) }
        # 无阶段观测掩码，零值可能是未进入该阶段，不能作为有证据的零耗时。
        foreach ($stage in $uiStages) { if ($row[$stage] -gt 0) { $times[$stage].Add($row[$stage]) } }
        if ($sameCommit) { $times.commit_interval_ms.Add(($row.commit_qpc-$trueStamp)*$scale) }
        if ($row.commit_status -eq 2) { $client.true_commits++; $trueStamp=$row.commit_qpc }
        elseif ($row.commit_status) { $trueStamp=0L }
        $row.true_stamp=$trueStamp
        $row.fold_commit=$row.folded -and $row.fold_active -and ($row.commit_status -eq 2 -or ($linked -and $prev.fold_commit -and $trueStamp))
        if ($bar) { Add-FoldCallback $row $prev $linked $sameCommit }
        $previous[$name]=$row; $ui.last_serial=$row.serial; $ui.last_end=$row.end_qpc; $ui.valid_callbacks++
        if ($row.failed -or $row.result -eq 3) { $ui.failed++ }
    }
    $ui.callback_rows=Csv-Rows (Join-Path $CaptureRoot 'ui3-frames.csv') ($integers+$flags+$reals+@('client','backend')) $action 32768
    if ($ui.callback_rows -ne $Joint.session['callbacks_retained']) { Add-Issue 'ui3-frames.csv 行数与 retained 不符' }
    if ($Batches.Count) { Add-Issue '批次执行掩码存在未保留的客户端回调' }
    if ($ui.unverified -or $ui.invalid) { Add-Issue '存在未证实或非法主栏提交，不能用回调结束时刻代替' }
    if ($ui.failed -or $ui.device_lost) { Add-Issue 'UI3 记录到回调失败或设备丢失' }
    if (-not $ui.clients.ContainsKey('Bar')) { Add-Issue '无有效主栏回调，无法验证收起' }
    foreach ($name in $ui.clients.Keys) { $ui.clients[$name].times=Measure-UiLists $byClient[$name] }
    $fold.missing=$fold.requests-$fold.matched
    if ($fold.missing) { Add-Issue ('收起请求缺少可关联的首次真实提交 '+$fold.missing+' 次') }
    $fold.times=Measure-UiLists $foldTimes
}

function Read-ZhaoxinEvidence($Joint) {
    $path=Join-Path $CaptureRoot 'zhaoxin-status.json'; $reportFile=New-Object IO.FileInfo((Join-Path $CaptureRoot 'zhaoxin-probe.txt'))
    $probe=@{status='not_collected';exit_code=$null;devices=(New-Object Collections.ArrayList);reason=$null;verified=$false}
    $Joint.zhaoxin=$probe
    $requested=$identityRecord -and $identityRecord['zhaoxin_probe'] -eq $true
    if (-not [IO.File]::Exists($path) -and -not $reportFile.Exists -and -not $requested) { return }
    try {
        $probe.status='unknown'; $run=Read-PerfJson $path
        $probe.status=Get-PerfJsonString $run 'status'; $probe.reason=$run['reason']
        if ($null -ne $run['exit_code']) { $probe.exit_code=Get-PerfJsonInteger $run 'exit_code' -2147483648 2147483647 }
        if ($probe.status -cne 'completed' -or $null -eq $probe.exit_code -or $probe.exit_code -ne 0) { Add-Issue ('独立兆芯探针未成功完成，状态 '+$probe.status+'，退出码 '+$probe.exit_code) }
        if (-not $reportFile.Exists -or $reportFile.Length -le 3 -or $reportFile.Length -gt 1048576) { throw '报告缺失、为空或超过 1 MiB' }
        $lines=[IO.File]::ReadAllLines($reportFile.FullName,(New-Object Text.UTF8Encoding($false,$true)))
        $device=$null; $hasHw=$false; $hasWarp=$false; $overall=$null; $failed=0
        foreach ($line in $lines) {
            if ($line.Contains('--simulate-broken-clear')) { throw '模拟故障自检，不能作为硬件测量' }
            if ($line -cmatch '^==== (硬件适配器 #[0-9]+|WARP（软件对照）) ====$') {
                if ($probe.devices.Count -ge 32) { throw '设备数超过 32' }
                $device=@{label=$Matches[1];backend=$null;adapter=$null;ids=$null;cases=@{}}
                [void]$probe.devices.Add($device)
            } elseif ($line -cmatch '^总体结果：(全部通过|存在失败项|存在中止项)$') {
                if ($overall) { throw '重复总体结果' }; $overall=$Matches[1]
            } elseif ($device) {
                if ($line -cmatch '^\s*适配器：(.+)$') { $device.adapter=$Matches[1] }
                elseif ($line -cmatch '^\s*(VendorId=0x[0-9A-Fa-f]+ DeviceId=0x[0-9A-Fa-f]+)') { $device.ids=$Matches[1] }
                elseif ($line -cmatch '^\s*驱动类型=(HARDWARE|WARP)\b') {
                    if ($device.backend -or (($Matches[1] -eq 'WARP') -ne $device.label.StartsWith('WARP'))) { throw '设备与后端不符' }
                    $device.backend=$Matches[1]
                    if ($device.backend -eq 'WARP') { $hasWarp=$true } else { $hasHw=$true }
                } elseif ($line -cmatch '^\s*\[(通过|失败|中止)\] (A1|A2|B0|B1|B2|C1|D1|D2)\b') {
                    if ($device.cases.ContainsKey($Matches[2])) { throw '同一设备出现重复用例' }
                    $device.cases[$Matches[2]]=$Matches[1]; if ($Matches[1] -ne '通过') { $failed++ }
                }
            }
        }
        if (-not $hasHw -or -not $hasWarp) { throw '硬件或 WARP 对照缺失' }
        foreach ($device in $probe.devices) {
            if (-not $device.adapter -or -not $device.ids) { throw '设备名称或厂商、设备标识缺失' }
            if (-not $device.backend -or $device.cases.Count -ne 8) { throw '存在设备未测全 A1 至 D2' }
        }
        if (-not $overall -or ($probe.status -eq 'completed' -and ($failed -or $overall -ne '全部通过'))) { throw '总体判定、逐项结果与完成状态不符' }
        $probe.verified=$true
    } catch { $probe.validation_error=$_.Exception.Message; Add-Issue ('兆芯探针证据不足，'+$probe.validation_error) }
}

function Analyze-JointDiagnostics {
    $joint=@{coverage='unavailable'}
    try {
        Read-JointSession $joint
        $requests=New-Object Collections.ArrayList; $batches=@{}
        Read-JointEvents $joint $requests
        Read-UiBatches $joint $batches
        Read-UiFrames $joint $batches $requests
        $joint.coverage='complete'
    } catch { Add-Issue ('联合诊断证据不可用，'+$_.Exception.Message) }
    Read-ZhaoxinEvidence $joint
    if ($joint.coverage -eq 'complete' -and $totals.validation_issues) { $joint.coverage='partial' }
    return $joint
}

function Append-JointReport($Builder,$Joint) {
    [void]$Builder.AppendLine('')
    [void]$Builder.AppendLine('## 同轮书写与主栏收起')
    if ($Joint.coverage -eq 'unavailable') {
        [void]$Builder.AppendLine('联合诊断文件缺失或无法核验。本轮收起延迟、动画间隔与纠正情况未知，详见末尾的完整性记录。')
    } else {
        $s=$Joint.session; $ui=$Joint.ui3; $fold=$Joint.fold; $events=$Joint.events; $counts=$events.counts
        if ($Joint.coverage -eq 'partial') { [void]$Builder.AppendLine('**证据不完整。下列数字仅来自可核对的保留样本，缺口或失败见报告末尾。**') }
        [void]$Builder.AppendLine('最终进程 PID '+$s['pid']+'，QPC 频率 '+$s['qpc_frequency']+' Hz。UI3 稳态时钟换算为 QPC，校准窗口宽 '+$s['clock_uncertainty_qpc']+' tick（'+(Display-Number $Joint.clock_uncertainty_ms)+' ms）。')
        [void]$Builder.AppendLine('')
        [void]$Builder.AppendLine('| 证据 | 观测 | 保留 | 掉样 | CSV 行 | 校验有效 |')
        [void]$Builder.AppendLine('|---|---:|---:|---:|---:|---:|')
        [void]$Builder.AppendLine('| UI3 回调 | '+$s['callbacks_seen']+' | '+$s['callbacks_retained']+' | '+$s['callbacks_dropped']+' | '+$ui.callback_rows+' | '+$ui.valid_callbacks+' |')
        [void]$Builder.AppendLine('| 调度批次 | '+$s['batches_seen']+' | '+$s['batches_retained']+' | '+$s['batches_dropped']+' | '+$ui.batch_rows+' | '+$ui.valid_batches+' |')
        [void]$Builder.AppendLine('| 业务事件 | '+$s['events_seen']+' | '+$s['events_retained']+' | '+$s['events_dropped']+' | '+$events.rows+' | '+$events.valid+' |')
        [void]$Builder.AppendLine('')
        [void]$Builder.AppendLine('已接受起笔 '+$counts.stroke+' 次，绘制触发 '+$counts.fold_draw+' 次，擦除触发 '+$counts.fold_erase+' 次，跳过 '+$counts.fold_skip+' 次，缺少决策 '+$events.missing_decision+' 次。')
        if (-not $fold.requests) { [void]$Builder.AppendLine('未观察到绘制或擦除触发的自动收起。若只记录到跳过，不能据此判断收起性能。') }
        else {
            [void]$Builder.AppendLine('收起请求 '+$fold.requests+' 次，可关联首次真实提交 '+$fold.matched+' 次，缺证 '+$fold.missing+' 次（含校准边界或请求落在回调内 '+$fold.ambiguous+' 次）。仅将目标收起且 commit_status=2 的主栏软件事务与此前请求按时间配对，不代表屏幕已显示。')
            if ($fold.matched) { [void]$Builder.AppendLine('从请求到首次真实提交期间，有 '+$fold.requests_with_draw+' 次与包含 Draw 调用的 Draw3 工作帧重叠。时间重叠本身不能证明因果关系。') }
        }
        [void]$Builder.AppendLine('')
        [void]$Builder.AppendLine('| 时段 | 有效样本 | P50 ms | P95 ms | P99 ms | 最大 ms |')
        [void]$Builder.AppendLine('|---|---:|---:|---:|---:|---:|')
        $labels=@('起笔 → 收起请求','请求 → 首次真实收起提交','起笔 → 首次真实收起提交','收起动画回调耗时','动画内活动回调间隔','上次回调结束 → 本次回调开始','动画内真实提交间隔','动画内原始 dt','动画实际使用 dt','调度整批耗时')
        $measures=@('stroke_to_request_ms','request_to_commit_ms','stroke_to_commit_ms','work_ms','active_interval_ms','between_callbacks_ms','commit_interval_ms','raw_dt_ms','used_dt_ms','batch')
        for ($i=0;$i -lt $measures.Length;$i++) {
            if ($measures[$i] -eq 'batch') { $d=$ui.batch_work } else { $d=$fold.times[$measures[$i]] }
            [void]$Builder.AppendLine('| '+$labels[$i]+' | '+$d.count+' | '+(Display-Number $d.p50_ms)+' | '+(Display-Number $d.p95_ms)+' | '+(Display-Number $d.p99_ms)+' | '+(Display-Number $d.max_ms)+' |')
        }
        [void]$Builder.AppendLine('')
        foreach ($match in @($fold.first_commits | Sort-Object -Property @{Expression={$_.stroke_to_commit_ms};Descending=$true} | Select-Object -First 3)) {
            [void]$Builder.AppendLine('- 起笔 #'+$match.stroke_id+' → '+$match.event+' #'+$match.id+' → 主栏回调 #'+$match.serial+'（提交 QPC '+$match.first_commit_qpc+'），分别耗时 '+(Display-Number (($match.qpc-$match.stroke_qpc)*1000.0/$s['qpc_frequency']))+' 和 '+(Display-Number $match.request_to_commit_ms)+' ms。')
        }
        [void]$Builder.AppendLine('')
        [void]$Builder.AppendLine('收起目标且主栏时间线活跃的回调 '+$fold.active_frames+' 次，尝试提交 '+$fold.attempted+' 次，真实成功 '+$fold.commits+' 次，失败 '+$fold.failed+' 次，延后 '+$fold.deferred+' 次。包括可能由其他操作触发的收起，不能全部归给书写。')
        [void]$Builder.AppendLine('按调度器实际目标记录了 30 帧/秒 '+$Joint.batches_at_30_fps+' 批、60 帧/秒 '+$Joint.batches_at_60_fps+' 批。收起活动回调间隔超过所在批次预算的有 '+$fold.over_budget+' 次，达到 50 ms 的有 '+$fold.long_intervals+' 次。只连接同一客户端、设备代次和活动段的有效前戳。空闲唤醒与动画外间隔已排除，只有实际推进才统计使用的 dt。')
        if (-not $fold.times.active_interval_ms.count) { [void]$Builder.AppendLine('没有连续的收起动画帧，不能评价动画是否流畅。') }
        if ($fold.active_frames) {
            [void]$Builder.AppendLine('')
            [void]$Builder.AppendLine('### 主栏慢帧与 Draw3 重叠')
            [void]$Builder.AppendLine('其中可关联绘制或擦除请求的连续动画帧 '+$fold.trigger_frames+' 个，慢帧候选 '+$fold.trigger_slow+' 个。未关联的动画保留在总量中，不能归为起笔引发。')
            [void]$Builder.AppendLine('活动回调间隔从上次回调起点算起。两次回调之间的时间可能包含正常帧率等待、同线程其他客户端回调或线程调度，不能都归为主栏绘制耗时。')
            [void]$Builder.AppendLine('有 Draw3 工作重叠的收起回调窗口 '+$fold.overlap_frames+' 个，其中有 Draw 调用 '+$fold.with_draw+' 个。回调耗时、活动间隔或真实提交间隔达到 50 ms 的候选 '+$fold.slow_frames+' 个，其中与 Draw 调用帧重叠 '+$fold.slow_with_draw+' 个，与 Draw3 工作时长达到 50 ms 的帧重叠 '+$fold.slow_with_long_work+' 个。')
            [void]$Builder.AppendLine('窗口从上一动画回调起点到本次回调结束，首帧从自身起点开始。按窗口计数，同一 Draw3 帧可跨窗口。重叠可能受校准误差影响的窗口有 '+$fold.uncertain_frames+' 个，相关边界样本未计入确认重叠。只看帧工作区间，时间重叠不能证明资源争用或因果关系。')
            [void]$Builder.AppendLine('')
            [void]$Builder.AppendLine('| 主栏序号 / 请求 / 目标帧率 | 宽度 / 不透明度 | 活动 / 提交间隔 ms | 回调之间 / 本次回调 ms | 最长正耗时阶段 ms | 重叠工作帧 / 有 Draw | 重叠中最慢 Draw3 帧及整帧耗时 ms | 几何 / Map / 提交绘制 / Present ms |')
            [void]$Builder.AppendLine('|---|---|---|---:|---|---|---|---|')
            foreach ($sample in @($fold.slowest | Sort-Object -Property @{Expression={$_.peak_ms};Descending=$true})) {
                $draw=$sample.draw3; $peak='未确认'; $details='不可用'
                if ($draw) {
                    $peak=$draw.host+' #'+$draw.serial+' '+(Display-Number $draw.work_ms)
                    $details=(Display-Number $draw.geometry_ms)+' / '+(Display-Number $draw.upload_map_ms)+' / '+(Display-Number $draw.draw_submit_ms)+' / '+(Display-Number $draw.present_ms)
                }
                [void]$Builder.AppendLine('| '+$sample.serial+' / '+$sample.trigger+' #'+$sample.request_id+' / '+$sample.target_fps+' | '+(Display-Number $sample.width)+' / '+(Display-Number $sample.opacity)+' | '+(Display-Number $sample.interval_ms)+' / '+(Display-Number $sample.commit_interval_ms)+' | '+(Display-Number $sample.between_callbacks_ms)+' / '+(Display-Number $sample.work_ms)+' | '+$sample.stage+' '+(Display-Number $sample.stage_ms)+' | '+$sample.overlap_frames+' / '+$sample.draw_frames+' | '+$peak+' | '+$details+' |')
            }
        }
        [void]$Builder.AppendLine('')
        [void]$Builder.AppendLine('### UI3 客户端与慢阶段')
        [void]$Builder.AppendLine('批次设备丢失 '+$ui.device_lost+' 次，尝试恢复 '+$ui.recovery+' 次。回调中主栏提交戳未证实 '+$ui.unverified+' 次，非法 '+$ui.invalid+' 次。Retry 单独计数，不视作失败。')
        [void]$Builder.AppendLine('')
        [void]$Builder.AppendLine('| 客户端 | 回调数（硬件 / WARP） | Idle / Continue / Retry / DeviceLost / Stop | 尝试 / 声明提交 / 失败 / 延后 | 回调 P95 / 最大 ms | 活动间隔 P95 / 最大 ms | 回调 / 间隔 ≥50 ms | 光影切片 / 未命中 / 创建 / 失败 |')
        [void]$Builder.AppendLine('|---|---|---|---|---|---|---|---|')
        $clientNames=@(); $peakClient=$null; $peakStage=$null
        foreach ($name in $uiClients) {
            $c=$ui.clients[$name]; if (-not $c) { continue }; $clientNames+=$name
            $work=$c.times.work_ms; $gap=$c.times.active_interval_ms
            if (-not $peakClient -or $work.p95_ms -gt $ui.clients[$peakClient].times.work_ms.p95_ms) { $peakClient=$name }
            [void]$Builder.AppendLine('| '+$name+' | '+$c.callbacks+'（'+$c.hardware+' / '+$c.warp+'） | '+$c.idle+' / '+$c.continued+' / '+$c.retry+' / '+$c.device_lost+' / '+$c.stop+' | '+$c.attempted+' / '+$c.committed+' / '+$c.failed+' / '+$c.deferred+' | '+(Display-Number $work.p95_ms)+' / '+(Display-Number $work.max_ms)+' | '+(Display-Number $gap.p95_ms)+' / '+(Display-Number $gap.max_ms)+' | '+$c.slow+' / '+$c.long_intervals+' | '+$c.light_slices+' / '+$c.light_misses+' / '+$c.light_creates+' / '+$c.light_failures+' |')
        }
        [void]$Builder.AppendLine('')
        if ($peakClient) {
            $work=$ui.clients[$peakClient].times.work_ms
            [void]$Builder.AppendLine('回调 P95 最高的客户端是 '+$peakClient+'，耗时 '+(Display-Number $work.p95_ms)+' ms（'+$work.count+' 次）。')
        } else { [void]$Builder.AppendLine('没有有效客户端回调，无法比较各阶段。') }
        [void]$Builder.AppendLine('下表每格为正耗时样本数、P95 和最大值（ms）。无阶段掩码，零值可能表示未进入阶段，统一排除。资源、绘制等阶段可能相互包含，不能相加或当作 GPU 耗时。未列客户端没有保留有效回调。')
        [void]$Builder.AppendLine('')
        [void]$Builder.AppendLine('| 阶段 | '+((@('收起动画')+$clientNames) -join ' | ')+' |')
        [void]$Builder.AppendLine('|---|---|'+('---|'*$clientNames.Length))
        for ($i=0;$i -lt $uiStages.Length;$i++) {
            $line='| '+$uiStageLabels[$i]+' | '
            foreach ($name in @('fold')+$clientNames) {
                if ($name -eq 'fold') {
                    $d=$fold.times[$uiStages[$i]]
                    if ($d.count -and (-not $peakStage -or $d.p95_ms -gt $peakStage.p95_ms)) { $peakStage=$d; $peakLabel=$uiStageLabels[$i] }
                } else { $d=$ui.clients[$name].times[$uiStages[$i]] }
                if ($d.count) { $line+=[string]$d.count+' / '+(Display-Number $d.p95_ms)+' / '+(Display-Number $d.max_ms)+' | ' } else { $line+='— | ' }
            }
            [void]$Builder.AppendLine($line.TrimEnd())
        }
        [void]$Builder.AppendLine('')
        if ($peakStage) { [void]$Builder.AppendLine('收起期间正耗时样本 P95 最高的阶段是 '+$peakLabel+'，耗时 '+(Display-Number $peakStage.p95_ms)+' ms（'+$peakStage.count+' 次）。各阶段样本数可能不同，需对照同一回调的明细。') }
        [void]$Builder.AppendLine('### 形状纠正与瓦片合成')
        $corr=$Joint.correction
        [void]$Builder.AppendLine('开始 '+$counts.correction_begin+' 次，成功应用 '+$counts.correction_applied+' 次，失败 '+$counts.correction_failed+' 次，延后 '+$counts.correction_deferred+' 次，缺结果 '+$corr.missing_result+' 次。成功应用耗时 P95 '+(Display-Number $corr.applied_elapsed.p95_ms)+' ms。')
        [void]$Builder.AppendLine('暂存池整组清除 '+$counts.tile_pool+' 次，单项 '+$counts.tile_single+' 次，回退 '+$counts.tile_fallback+' 次。多贡献瓦片记录 '+$corr.multi_tiles+' 条，其中按纠正 ID 关联 '+$corr.linked_multi_tiles+' 条。独立回放记录 '+$counts.tile_replay+' 条，切片序数从 1 起，不能当作贡献数。')
        if (-not $corr.applied_with_multi_tiles) { [void]$Builder.AppendLine('没有同时包含纠正成功与多贡献瓦片的直接记录，无法确认本轮走到该组合。') }
        else { [void]$Builder.AppendLine('成功纠正中有 '+$corr.applied_with_multi_tiles+' 次出现多贡献瓦片，其中 '+$corr.applied_with_pool+' 次进入暂存池整组清除。合成路径记录不能证明屏幕是否出现重复纹理。') }
        if ($counts.tile_replay) { [void]$Builder.AppendLine('已观察到的最大回放切片序数为 '+$corr.max_slice+'。有 '+$corr.applied_with_replay+' 次成功纠正关联了回放。') }
        foreach ($example in @($corr.examples | Sort-Object -Property @{Expression={$_.id}})) {
            if ($example.tile) { [void]$Builder.AppendLine('- 纠正 #'+$example.id+'，来源 '+$example.sources+' 项，结果 '+$example.result+'，多贡献瓦片 '+$example.multi_tiles+' 条，示例 ('+$example.tile.x+', '+$example.tile.y+')，'+$example.tile.path+'，贡献 '+$example.tile.items+' 项。') }
        }
    }
    [void]$Builder.AppendLine('')
    [void]$Builder.AppendLine('### 兆芯独立离屏探针')
    foreach ($item in $hosts) {
        $deviceInfo=$item.initialization
        if ($deviceInfo -and $deviceInfo['adapter_available'] -eq $true -and $deviceInfo['vendor_id'] -is [long] -and $deviceInfo['device_id'] -is [long]) {
            $ids='VendorId=0x{0:X4} DeviceId=0x{1:X4}' -f $deviceInfo['vendor_id'],$deviceInfo['device_id']
            [void]$Builder.AppendLine('- 产品 '+$item.host+' 使用 '+$deviceInfo['adapter_description']+'，'+$ids+'，driver_type='+$deviceInfo['actual_driver_type']+'。')
        }
    }
    $probe=$Joint.zhaoxin
    if ($probe.status -eq 'not_collected') { [void]$Builder.AppendLine('未选择或未采集独立探针，本轮没有硬件与 WARP 清除对照结论。') }
    else {
        [void]$Builder.AppendLine('状态 '+$probe.status+'，退出码 '+(Display-Number $probe.exit_code)+'。'+$probe.reason+' '+$probe.validation_error)
        [void]$Builder.AppendLine('')
        [void]$Builder.AppendLine('| 设备 | 后端 | A1 / A2 单片对照 | B0 / B1 / B2 整组清除 | C1 逐片清除 | D1 整组合成 | D2 逐片合成 |')
        [void]$Builder.AppendLine('|---|---|---|---|---|---|---|')
        foreach ($device in $probe.devices) {
            $case=$device.cases
            [void]$Builder.AppendLine('| '+$device.label+' '+$device.adapter+' '+$device.ids+' | '+$device.backend+' | '+$case.A1+' / '+$case.A2+' | '+$case.B0+' / '+$case.B1+' / '+$case.B2+' | '+$case.C1+' | '+$case.D1+' | '+$case.D2+' |')
        }
        [void]$Builder.AppendLine('')
        [void]$Builder.AppendLine('空项表示无证据。请对照 zhaoxin-probe.txt 和下方 Host 实际设备。离屏读回只能说明对应设备和测试场景中的结果，不能据此判定产品现场的驱动根因。')
    }
    [void]$Builder.AppendLine('')
    [void]$Builder.AppendLine('## Draw3 帧、输入与实际设备')
}

$launch=$null; $completion=$null; $collector=$null; $captureIdentityVerified=$false
$identityRecord=$null; $drawSequences=@{}; $revisions=@{}
$hasV5=[IO.File]::Exists((Join-Path $CaptureRoot 'diagnostic-session.json'))
try {
    # 先看包声明。即使中途退出而缺少 completion 或诊断文件，仍应明确报告缺证。
    if ([IO.File]::Exists((Join-Path $CaptureRoot 'collector-session.json'))) {
        $identityRecord=Read-PerfJson (Join-Path $CaptureRoot 'collector-session.json')
        if ($identityRecord.ContainsKey('package_revision')) {
            $revisions.collector=Get-PerfJsonInteger $identityRecord 'package_revision' 1 5
            if ($revisions.collector -eq 5) { $hasV5=$true }
        }
    }
    # 离线结果允许移动/改名；按记录中的原始目录及同会话身份核对，不拿分析机路径替换现场身份。
    $launch=Read-PerfJson (Join-Path $CaptureRoot 'launch.json'); Test-PerfIdentity $launch $null $CaptureRoot $true
    if ($launch['status'] -ne 'started') { throw 'launch status 不符' }
    $completion=Read-PerfJson (Join-Path $CaptureRoot 'completion.json'); Test-PerfIdentity $completion $launch $CaptureRoot $true
    [void](Get-PerfJsonInteger $completion 'exit_code' -2147483648 2147483647)
    if ($identityRecord) {
        if ((Get-PerfJsonString $identityRecord 'session_id') -cne $launch['session_id'] -or (Get-PerfJsonString $identityRecord 'exe_path') -cne $launch['exe_path']) { throw 'collector / 最终会话身份不符' }
    }
    $captureIdentityVerified=$true
    if ($completion['status'] -ne 'completed' -or $completion['export_succeeded'] -isnot [bool] -or $completion['capture_complete'] -isnot [bool] -or $completion['export_succeeded'] -ne $true -or $completion['capture_complete'] -ne $true) { Add-Issue ('软件未完整完成采集: ' + $completion['status'] + ' / ' + $completion['reason']) }
    if ([IO.File]::Exists((Join-Path $CaptureRoot 'collector-status.json'))) {
        $collector=Read-PerfJson (Join-Path $CaptureRoot 'collector-status.json')
        if ($collector['status'] -ne 'completed') { Add-Issue ('采集器未完成: ' + $collector['reason']) }
    }
} catch { Add-Issue ('启动/完成握手不可验证: ' + $_.Exception.Message) }

$hostDirectories=@(Get-ChildItem -LiteralPath $CaptureRoot -ErrorAction SilentlyContinue | Where-Object { $_.PSIsContainer -and $_.Name -match '^host-[0-9]{4,}$' } | Sort-Object Name)
if ($hostDirectories.Length -gt $hostBudget) { Add-Issue 'Host 数超过 16，后续未分析'; $totals.analysis_truncated++; $hostDirectories=@($hostDirectories | Select-Object -First $hostBudget) }
foreach ($directory in $hostDirectories) {
    $hostName=$directory.Name; $hostSummary=@{host=$hostName;session=$null;initialization=$null;frames_valid=0;frames_invalid=0;inputs_valid=0;inputs_invalid=0;coverage_ms=$null}; $session=$null
    try {
        $session=Read-PerfJson (Join-Path $directory.FullName 'session.json')
        $hostSummary.session=$session; $hostAvailable=$true
        if ($session.ContainsKey('package_revision')) {
            $revisions[$hostName]=Get-PerfJsonInteger $session 'package_revision' 1 5
            if ($revisions[$hostName] -eq 5) { $hasV5=$true }
        }
        $drawSequences[$hostName]=@{frames=(New-Object Collections.ArrayList);request=0;animation=0;last=0L}
        if ($session.ContainsKey('unavailable') -and $session['unavailable'] -isnot [bool]) { throw 'session unavailable 类型非法' }
        if ($session['unavailable'] -eq $true -or $session['status'] -eq 'unavailable') { $hostAvailable=$false; Add-Issue ($hostName + ': Host 性能采集明确 unavailable，不是有效空数据') }
        $hostSchema=Get-PerfJsonInteger $session 'schema_version' 1 2; if ($hostSchema -gt $captureSchema) {$captureSchema=$hostSchema}; [void](Get-PerfJsonInteger $session 'qpc_frequency' 1)
        $frequency=[double]$session['qpc_frequency']; $hostSummary.session=$session
        if ($session['exported'] -isnot [bool] -or $session['exported'] -ne $true) { Add-Issue ($hostName + ': 导出未完成') }
        if (@('complete','startup_failed','run_failed','unavailable') -notcontains [string]$session['status']) { throw 'session status 不支持' }
        foreach ($kind in @('frames','inputs','receipts')) {
            $seen=Get-PerfJsonInteger $session ($kind+'_seen'); $retained=Get-PerfJsonInteger $session ($kind+'_retained'); $dropped=Get-PerfJsonInteger $session ($kind+'_dropped')
            if ($seen -ne ($retained+$dropped)) { Add-Issue ($hostName + ': ' + $kind + ' 分母 seen != retained+dropped') }
            $totals[$kind+'_seen']+=$seen; $totals[$kind+'_retained']+=$retained; $totals[$kind+'_dropped']+=$dropped
        }
        $totals.proof_overflow+=(Get-PerfJsonInteger $session 'proof_overflow'); $totals.invalid_intervals+=(Get-PerfJsonInteger $session 'invalid_intervals')
    } catch { Add-Issue ($hostName + ': ' + $_.Exception.Message); [void]$hosts.Add($hostSummary); continue }
    try {
        $init=Read-PerfJson (Join-Path $directory.FullName 'initialization.json'); [void](Get-PerfJsonInteger $init 'schema_version' 1 1); $hostSummary.initialization=$init
        foreach ($event in $init['events']) {
            try {
                $a=Number $event 'start_qpc'; $b=Number $event 'end_qpc'; [void](Signed $event 'hresult')
                if (-not [string]$event['stage'] -or $event['succeeded'] -isnot [bool] -or ($a -gt 0 -and $b -gt 0 -and $b -lt $a)) { throw '初始化事件字段/时间非法' }
            } catch { Add-Issue ($hostName + ' initialization: ' + $_.Exception.Message) }
        }
    } catch { Add-Issue ($hostName + ': ' + $_.Exception.Message) }
    if ($hostSchema -eq 2) {
        if ($graphics.coverage -eq 'not_collected_by_v1') {$graphics.coverage='collected_v2'}
        try {
            $raw=@{'session.json'=2;'initialization.json'=1;'frames.csv'=2;'input-events.csv'=1;'gpu.csv'=2;'resources.csv'=1;'graphics-calls.csv'=1;'slow-graphics-calls.csv'=1;'graphics-groups.csv'=1}
            foreach ($name in $raw.Keys) { if ($name -eq 'input-events.csv') {[void](Get-PerfJsonInteger $session['raw_schemas'] $name 1 2)} else {[void](Get-PerfJsonInteger $session['raw_schemas'] $name $raw[$name] $raw[$name])} }
        } catch { Add-Issue ($hostName+' raw_schemas: '+$_.Exception.Message) }
    }
    # 按 Host 协议解释 DrawingTool 和 TransparentPresentMode，旧包不接受新版枚举。
    $draw3V5=$revisions[$hostName] -eq 5 -or ($hasV5 -and -not $revisions.ContainsKey($hostName))
    $hostTools=$toolNames; $inkToolMask=487; $maxPresentMode=1
    if ($draw3V5) {
        $hostTools=$toolNames+@('Shape'); $inkToolMask=999 # 位 0..9，排除 Eraser 和 Laser。
        $maxPresentMode=4 # 追加 DwmBlurBehind、OpaqueHwndFlip 和 OpaqueWin7Sequential。
    }
    $state=@{previous=$null;previous_present=$null;first=$null;last=$null}
    $frameAction={param($row)
        if ($null -eq $row) { $totals.frames_invalid++; $hostSummary.frames_invalid++; $state.previous=$null; $state.previous_present=$null; return }
        $serial=Number $row 'frame_serial'; $start=Number $row 'start_qpc'; $end=Number $row 'end_qpc'; $chain=Number $row 'active_chain'
        foreach ($field in @('physical_before','physical_after','width','height','reason_flags','command_count','down_count','consumed_count','terminal_count','tool_mask','present_mode','content_revision','upload_bytes','map_failures','draw_calls','map_calls','discard_maps','no_overwrite_maps')) { [void](Number $row $field) }
        foreach ($field in @('dirty_left','dirty_top','dirty_right','dirty_bottom')) { [void](Signed $row $field) }
        [void](Flag $row 'full_present')
        $threadCpu=$null
        if ([string]$row.thread_cpu_ms -ne '') { $threadCpu=0.0; if (-not [double]::TryParse([string]$row.thread_cpu_ms,[Globalization.NumberStyles]::Float,[Globalization.CultureInfo]::InvariantCulture,[ref]$threadCpu) -or [double]::IsNaN($threadCpu) -or [double]::IsInfinity($threadCpu) -or $threadCpu -lt 0) { throw 'thread_cpu_ms 非法' } }
        if ($serial -eq 0 -or $start -eq 0 -or $end -lt $start) { throw '帧序号/时间非法' }
        $key=$hostName+':'+$serial; if ($frameIndex.ContainsKey($key)) { throw '重复帧身份' }
        if ($frameIndex.Count -ge $frameBudget) { $totals.analysis_truncated++; return }
        $api=Flag $row 'present_api_attempted'; $attempt=Flag $row 'present_attempted'; $success=Flag $row 'present_succeeded'; $hr=Signed $row 'present_hresult'; $present=Number $row 'present_return_qpc'
        $idle=Flag $row 'idle_boundary'; $target=Number $row 'output_target'; $revision=Number $row 'output_revision'; $epoch=Number $row 'device_epoch'
        if ($target -gt 1 -or (Number $row 'present_mode') -gt $maxPresentMode) { throw 'present mode/target 不支持' }
        if ($draw3V5 -and ((Number $row 'tool_mask') -gt 1023 -or ($row.ContainsKey('prior_tool_mask') -and (Number $row 'prior_tool_mask') -gt 1023))) { throw 'DrawingTool 掩码含未知位' }
        if ($success -and (-not $api -or -not $attempt -or $hr -ne 0 -or $present -lt $start -or $present -gt $end)) { throw '成功 Present 缺少有效 API/S_OK/时间证据' }
        $observed=Number $row 'stage_observed_mask'; $invalid=Number $row 'stage_invalid_mask'
        $stages=@{}; for ($bit=0; $bit -lt $stageNames.Length; $bit++) {
            $name=$stageNames[$bit]; $ticks=Number $row ($name+'_qpc'); $flagBit=[long][Math]::Pow(2,$bit)
            $stages[$name]=$null
            if (($observed -band $flagBit) -ne 0 -and ($invalid -band $flagBit) -eq 0) { $stages[$name]=[double]$ticks*1000.0/$frequency }
        }
        $priorStages=@{}; foreach ($name in $priorNames) {$priorStages[$name]=$null}
        if ($row.ContainsKey('prior_stage_observed_mask')) {
            $priorObserved=Number $row 'prior_stage_observed_mask'; $priorInvalid=Number $row 'prior_stage_invalid_mask'
            foreach ($name in $priorNames) {
                $ticks=Number $row ('prior_'+$name+'_qpc'); $bit=[Array]::IndexOf($stageNames,$name); $flagBit=[long][Math]::Pow(2,$bit)
                if (($priorObserved -band $flagBit) -ne 0 -and ($priorInvalid -band $flagBit) -eq 0) { $priorStages[$name]=[double]$ticks*1000.0/$frequency }
            }
            foreach ($name in @('upload_bytes','draw_calls','map_calls','down_count','consumed_count','tool_mask')) { [void](Number $row ('prior_'+$name)) }
            if ($priorInvalid -gt 0) { Add-Issue ($hostName + ': 前置阶段存在非法时间区间') }
        }
        $work=[double]($end-$start)*1000.0/$frequency; $interval=$null; $presentInterval=$null
        if ($state.previous) {
            if ($serial -le $state.previous.serial -or $start -lt $state.previous.start) { throw '帧序号/起点逆序' }
            if ($chain -gt 0 -and $chain -eq $state.previous.chain -and -not $state.previous.idle) { $interval=[double]($start-$state.previous.start)*1000.0/$frequency }
        }
        if ($success -and $state.previous_present -and $chain -gt 0 -and $chain -eq $state.previous_present.chain -and $target -eq $state.previous_present.target -and $revision -eq $state.previous_present.revision -and $epoch -eq $state.previous_present.epoch) {
            if ($present -lt $state.previous_present.qpc) { throw '成功呈现间隔逆序' }; $presentInterval=[double]($present-$state.previous_present.qpc)*1000.0/$frequency
        }
        $drawCalls=Number $row 'draw_calls'; $mapCalls=Number $row 'map_calls'
        $facts=@{host=$hostName;serial=$serial;start=$start;end=$end;present=$present;success=$success;api=$api;target=$target;revision=$revision;epoch=$epoch;chain=$chain;idle=$idle;draw_calls=$drawCalls;map_calls=$mapCalls;work_ms=$work;thread_cpu_ms=$threadCpu;consumed_count=(Number $row 'consumed_count');tool_mask=(Number $row 'tool_mask');call_intervals=(New-Object Collections.ArrayList);top_calls=(New-Object Collections.ArrayList)}
        if ($hostSchema -eq 2) {
            $frameSummaryValid=$true
            foreach ($prefix in @('graphics_','prior_graphics_')) {
                foreach ($part in @('leaf_qpc','call_count','invalid_count','observed_mask','invalid_mask')) { [void](Number $row ($prefix+$part) ($part -eq 'leaf_qpc')) }
                foreach ($operation in $graphicsOperations) { [void](Number $row ($prefix+$operation+'_qpc')); [void](Number $row ($prefix+$operation+'_count')) }
                $ticksSum=[decimal]0;$countSum=[decimal]0;$observed=Number $row ($prefix+'observed_mask');$invalid=Number $row ($prefix+'invalid_mask');$countsMask=0L
                for ($operationIndex=0;$operationIndex -lt $graphicsOperations.Length;$operationIndex++) {$operation=$graphicsOperations[$operationIndex];$ticksSum+=(Number $row ($prefix+$operation+'_qpc'));$operationCount=Number $row ($prefix+$operation+'_count');$countSum+=$operationCount;if ($operationCount -gt 0) {$countsMask=$countsMask -bor [long][Math]::Pow(2,$operationIndex)}}
                $leafValue=Number $row ($prefix+'leaf_qpc') $true
                if ($observed -gt 1023 -or $invalid -gt 1023 -or ($invalid -band $observed) -ne $invalid -or $countsMask -ne $observed -or $countSum -ne (Number $row ($prefix+'call_count')) -or $null -eq $leafValue -or $ticksSum -ne $leafValue -or (Number $row ($prefix+'invalid_count')) -gt $countSum) {$frameSummaryValid=$false;Add-Issue ($hostName+' frame '+$serial+' '+$prefix+'摘要和/掩码不符，残差不可用')}
            }
            $leafTicks=Number $row 'graphics_leaf_qpc' $true;$facts.graphics_leaf_ms=$null;if ($frameSummaryValid -and $null -ne $leafTicks) {$facts.graphics_leaf_ms=[double]$leafTicks*1000.0/$frequency}
            $facts.graphics_summary_valid=$frameSummaryValid;$facts.graphics_call_count=Number $row 'graphics_call_count'; $facts.graphics_invalid_count=Number $row 'graphics_invalid_count'; $facts.graphics_invalid_mask=Number $row 'graphics_invalid_mask'
            $facts.graphics_residual_ms=$null
            if ($null -ne $facts.graphics_leaf_ms -and $facts.graphics_leaf_ms -gt $work+0.000001) { Add-Issue ($hostName+' frame '+$serial+': leaf 计量超过帧工作区间，不能解释为精确覆盖') }
            elseif ($null -ne $facts.graphics_leaf_ms -and $facts.graphics_invalid_count -eq 0 -and $facts.graphics_invalid_mask -eq 0) { $facts.graphics_residual_ms=$work-$facts.graphics_leaf_ms }
            if ($null -ne $facts.graphics_leaf_ms) {Add-Metric 'graphics_frame_leaf' $facts.graphics_leaf_ms}
            if ($null -ne $facts.graphics_residual_ms) { Add-Metric 'graphics_frame_unattributed' $facts.graphics_residual_ms }
        }
        if ($drawCalls -gt 0) {
            $gpuCoverage.draw_frames++; Add-Metric 'render_frame_work' $work
            if ($target -eq 0) {$gpuCoverage.primary_draw_frames++;Add-Metric 'primary_render_frame_work' $work;if ($null -ne $threadCpu) {Add-Metric 'primary_render_owner_thread_cpu' $threadCpu};foreach ($stageName in $stageNames) {if ($null -ne $stages[$stageName]) {Add-Metric ('primary_render_cpu_'+$stageName) $stages[$stageName]}}} else {$gpuCoverage.selection_draw_frames++;Add-Metric 'selection_render_frame_work' $work}
            if (($facts.tool_mask -band $inkToolMask) -ne 0) {$gpuCoverage.ink_draw_frames++;Add-Metric 'ink_render_frame_work' $work}
            if ($null -ne $threadCpu) { Add-Metric 'render_owner_thread_cpu' $threadCpu }
            if ($null -ne $interval) { Add-Metric 'render_active_interval' $interval }
            if ($null -ne $presentInterval) { Add-Metric 'render_successful_present_interval' $presentInterval }
            foreach ($name in $stageNames) { if ($null -ne $stages[$name]) { Add-Metric ('render_cpu_'+$name) $stages[$name] } }
            $groupKey='target='+$target+'/tool_mask='+$facts.tool_mask+'/epoch='+$epoch
            if (-not $renderGroups.ContainsKey($groupKey) -and $renderGroups.Count -lt 128) { $renderGroups[$groupKey]=@{output_target=$target;tool_mask=$facts.tool_mask;device_epoch=$epoch;frames=0L;work=(New-Object 'Collections.Generic.List[double]');owner_cpu=(New-Object 'Collections.Generic.List[double]');active=(New-Object 'Collections.Generic.List[double]');present=(New-Object 'Collections.Generic.List[double]')} }
            if ($renderGroups.ContainsKey($groupKey)) { $g=$renderGroups[$groupKey]; $g.frames++; $g.work.Add($work); if ($null -ne $threadCpu) {$g.owner_cpu.Add($threadCpu)}; if ($null -ne $interval) {$g.active.Add($interval)}; if ($null -ne $presentInterval) {$g.present.Add($presentInterval)} }
            else { $totals.analysis_truncated++ }
        }
        if ($api) { Add-Metric 'present_api_frame_work' $work }
        Add-Metric 'frame_consumed_batches' ([double]$facts.consumed_count)
        $frameIndex[$key]=$facts; $state.previous=$facts
        if ($success) { $state.previous_present=@{qpc=$present;chain=$chain;target=$target;revision=$revision;epoch=$epoch} }
        if ($idle) { $state.previous_present=$null; $totals.idle_boundaries++ }
        if ($null -eq $state.first) { $state.first=$start }; $state.last=$end
        Add-Metric 'frame_work' $work
        if ($null -ne $threadCpu) { Add-Metric 'owner_thread_cpu' $threadCpu }
        foreach ($name in $stageNames) { if ($null -ne $stages[$name]) { Add-Metric ('cpu_'+$name) $stages[$name] } }
        foreach ($name in $priorNames) { if ($null -ne $priorStages[$name]) { Add-Metric ('cpu_prior_'+$name) $priorStages[$name] } }
        if ($null -ne $interval) { Add-Metric 'active_interval' $interval; $totals.active_intervals++ }
        if ($null -ne $presentInterval) { Add-Metric 'successful_present_interval' $presentInterval }
        if ($attempt) { $totals.present_attempted++ }
        if ($api) { $totals.present_api_attempted++; if (-not $success) { $totals.present_failure++; if ($hr -ge 0) { $totals.present_non_s_ok_status++ } } }
        elseif ($attempt -and $hr -lt 0) { $totals.present_preparation_failure++ }
        elseif ($attempt) { $totals.present_noop++ }
        if ($success) { $totals.present_success++ }
        $totals.frames_valid++; $hostSummary.frames_valid++
        $entry=@{host=$hostName;frame_serial=$serial;work_ms=$work;active_interval_ms=$interval;successful_present_interval_ms=$presentInterval;geometry_ms=$stages.geometry;present_ms=$stages.present;control_ms=$stages.control;model_update_ms=$stages.model_update;model_predict_ms=$stages.model_predict;ulw_map_ms=$stages.ulw_map;ulw_rows_ms=$stages.ulw_rows;ulw_update_ms=$stages.ulw_update;present_succeeded=$success;present_hresult=$hr;present_mode=$row.present_mode;output_target=$target;reason_flags=$row.reason_flags;tool_mask=$row.tool_mask;physical_before=$row.physical_before;physical_after=$row.physical_after;consumed_count=$row.consumed_count;command_count=$row.command_count;width=$row.width;height=$row.height;upload_bytes=$row.upload_bytes;draw_calls=$drawCalls;map_calls=$mapCalls;upload_map_ms=$stages.upload_map;upload_copy_ms=$stages.upload_copy;draw_submit_ms=$stages.draw_submit;map_failures=$row.map_failures;device_epoch=$epoch}
        $facts.entry=$entry
        $sequence=$drawSequences[$hostName]
        if ($sequence.last -le $start) { [void]$sequence.frames.Add($facts); $sequence.last=$end }
        elseif ($hasV5) { Add-Issue ($hostName+' Draw3 同一 owner 工作区间相交，跳过该帧关联') }
        # 保留低工作成本但活动/呈现间隔异常的帧；峰值只是排序依据，不能当作可相加的总耗时。
        $entry.diagnostic_peak_ms=$work; $entry.prior_peak_ms=$null
        foreach ($name in $priorNames) { $entry['prior_'+$name+'_ms']=$priorStages[$name]; if ($null -ne $priorStages[$name]) { $entry.diagnostic_peak_ms=[Math]::Max($entry.diagnostic_peak_ms,$priorStages[$name]); if ($null -eq $entry.prior_peak_ms -or $priorStages[$name] -gt $entry.prior_peak_ms) {$entry.prior_peak_ms=$priorStages[$name]} } }
        foreach ($gap in @($interval,$presentInterval)) { if ($null -ne $gap) {$entry.diagnostic_peak_ms=[Math]::Max($entry.diagnostic_peak_ms,$gap)} }
        $entry.deadline_wait_ms=$stages.deadline_wait; $entry.idle_wait_ms=$stages.idle_wait
        foreach ($name in @('upload_bytes','draw_calls','map_calls','down_count','consumed_count','tool_mask')) {$entry['prior_'+$name]=$row['prior_'+$name]}
        if ($longFrames.Count -lt 100) { [void]$longFrames.Add($entry) }
        else { $minimum=0; for ($j=1;$j -lt $longFrames.Count;$j++) { if ($longFrames[$j].diagnostic_peak_ms -lt $longFrames[$minimum].diagnostic_peak_ms) { $minimum=$j } }; if ($entry.diagnostic_peak_ms -gt $longFrames[$minimum].diagnostic_peak_ms) { $longFrames[$minimum]=$entry } }
    }
    $frameRequired=@('frame_serial','start_qpc','end_qpc','present_return_qpc','active_chain','idle_boundary','physical_before','physical_after','width','height','reason_flags','command_count','down_count','consumed_count','terminal_count','tool_mask','dirty_left','dirty_top','dirty_right','dirty_bottom','full_present','thread_cpu_ms','draw_calls','map_calls','discard_maps','no_overwrite_maps','present_attempted','present_api_attempted','present_succeeded','present_hresult','present_mode','output_target','output_revision','content_revision','stage_observed_mask','stage_invalid_mask','upload_bytes','map_failures','device_epoch')
    foreach ($name in $stageNames) { $frameRequired+=($name+'_qpc') }
    if ($hostSchema -eq 2) { foreach ($prefix in @('graphics_','prior_graphics_')) { foreach ($part in @('leaf_qpc','call_count','invalid_count','observed_mask','invalid_mask')) {$frameRequired+=($prefix+$part)}; foreach ($name in $graphicsOperations) {$frameRequired+=($prefix+$name+'_qpc');$frameRequired+=($prefix+$name+'_count')} } }
    $frameRows=Csv-Rows (Join-Path $directory.FullName 'frames.csv') $frameRequired $frameAction ([Math]::Max(0,$frameBudget-[int]$totals.frames_csv_rows))
    $totals.frames_csv_rows+=$frameRows
    if ($frameRows -ne [long]$session['frames_retained']) { Add-Issue ($hostName + ': frames CSV 行数与 retained 不符') }
    if ($null -ne $state.first) { $hostSummary.coverage_ms=[double]($state.last-$state.first)*1000.0/$frequency; $hostSummary.first_frame_qpc=$state.first; $hostSummary.last_frame_qpc=$state.last }
    $lifecycleHost=Analyze-InputLifecycle $directory.FullName $hostName $session $hostSummary.initialization $draw3V5
    $seenTokens=@{}; $publishedKeys=@{}; $inputState=@{last=$null}
    $inputAction={param($row)
        if ($null -eq $row) { $totals.input_invalid++; $hostSummary.inputs_invalid++; return }
        $token=Number $row 'callback_token'; $phaseNumber=Number $row 'phase'; if ($token -eq 0 -or $phaseNumber -gt 3 -or $seenTokens.ContainsKey([string]$token)) { throw '输入 callback/phase 身份非法' }
        foreach ($field in @('tablet_context_id','contact_id','device_type','packet_count','callback_entry_qpc','source_qpc','published_qpc','callback_end_qpc','record_id','generation','sequence','admission_revision','consume_qpc','process_end_qpc','adopt_qpc','raster_qpc','stored_qpc','present_return_qpc','frame_serial','workspace_id','page_id','scene_generation','raster_generation','output_generation','output_target','output_revision','content_token','item_token','proof_kind')) { [void](Number $row $field) }
        if (@('published','publish_rejected','state_busy','decoder_missing','decode_failed','touchpad_filtered','no_binding','cancelled','invalid_argument','unknown') -notcontains [string]$row.callback_outcome -or -not [string]$row.outcome) { throw 'callback/outcome 枚举缺失或非法' }
        $seenTokens[[string]$token]=$true
        $phaseName=@('Down','Move','Up','Cancelled')[[int]$phaseNumber]
        $tool='unknown'; if ($row.ContainsKey('effective_tool')) { $toolCode=Number $row 'effective_tool'; if ($toolCode -lt $hostTools.Length) { $tool=$hostTools[[int]$toolCode] } elseif ($toolCode -ne 4294967295) { throw 'effective_tool 非法枚举' } }
        $toolKey=$tool+':'+$phaseName
        if (-not $toolPhases.ContainsKey($toolKey)) { $toolPhases[$toolKey]=@{tool=$tool;phase=$phaseName;callbacks=0L;consumed=0L;confirmed=0L;unsupported=0L;unconfirmed=0L} }
        $toolPhase=$toolPhases[$toolKey]; $toolPhase.callbacks++
        if (-not $phases.ContainsKey($phaseName)) { $phases[$phaseName]=@{callbacks=0L;packets=0L;published=0L;consumed=0L;confirmed=0L;unconfirmed=0L;unsupported=0L;invalid_time=0L;outcomes=@{}} }
        $phase=$phases[$phaseName]; $phase.callbacks++; $phase.packets+=(Number $row 'packet_count'); Count-Key $phase.outcomes ([string]$row.outcome)
        $entry=Number $row 'callback_entry_qpc'; if ($entry -eq 0) { throw '缺少 callback 起点' }
        if ($null -ne $inputState.last -and $entry -ge $inputState.last) { Add-Metric 'input_callback_gap' ([double]($entry-$inputState.last)*1000.0/$frequency) }; $inputState.last=$entry
        $prefix='input_'+$phaseName+'_'
        $published=Flag $row 'publication_succeeded'; $supported=Flag $row 'proof_supported'; $validProof=Flag $row 'proof_valid'
        $consume=Number $row 'consume_qpc'; $raster=Number $row 'raster_qpc'; $present=Number $row 'present_return_qpc'; $frameSerial=Number $row 'frame_serial'
        $record=Number $row 'record_id'; $generation=Number $row 'generation'; $sequence=Number $row 'sequence'; $source=Number $row 'source_qpc'; [void](Number $row 'admission_revision')
        if ($row.ContainsKey('invalidation_reason')) {Count-Key $inputLifecycle.invalidation_reasons ([string](Number $row 'invalidation_reason'))}
        $timeValid=$true
        try {
            [void](Add-Delta $row 'callback_entry_qpc' 'callback_end_qpc' ($prefix+'callback_total') $frequency)
            if ($published) {
                if ($record -eq 0 -or $generation -eq 0 -or $sequence -eq 0 -or ($sequence % 2) -ne 0 -or $source -eq 0 -or (Number $row 'published_qpc') -eq 0) { throw '发布输入身份不完整/奇数 sequence' }
                $publicationKey=Lifecycle-Key $row 'admission_revision'
                if ($publishedKeys.ContainsKey($publicationKey)) { throw '重复 publication 身份' }
                $publishedKeys[$publicationKey]=($phaseNumber -eq 0)
                if ($phaseNumber -eq 0 -and $lifecycleHost.collected) {
                    $down=$lifecycleHost.by_key[$publicationKey]
                    if ($down) {
                        if (-not $down.requires_rts -or $down.tablet_context_id -ne $row.tablet_context_id -or $down.contact_id -ne $row.contact_id) {
                            $lifecycleHost.complete=$false; throw 'RTS Down 与生命周期的后端或接触身份不符'
                        }
                        $lifecycleHost.published_matches++; $inputLifecycle.published_down_with_lifecycle++
                    } else {
                        $lifecycleHost.published_missing++; $inputLifecycle.published_down_without_lifecycle_evidence++
                        if ($lifecycleHost.complete -and $captureIdentityVerified -and $completion['capture_complete'] -eq $true) { $inputLifecycle.not_dequeued_with_complete_lifecycle++ }
                    }
                }
                [void](Add-Delta $row 'callback_entry_qpc' 'published_qpc' ($prefix+'callback_publish') $frequency); $phase.published++
                [void](Add-Delta $row 'source_qpc' 'published_qpc' ($prefix+'source_publish') $frequency)
                if ($consume -gt 0) {
                    [void](Add-Delta $row 'published_qpc' 'consume_qpc' ($prefix+'publish_consume') $frequency)
                    [void](Add-Delta $row 'callback_entry_qpc' 'consume_qpc' ($prefix+'callback_consume') $frequency); $phase.consumed++
                    [void](Add-Delta $row 'source_qpc' 'consume_qpc' ($prefix+'source_consume') $frequency)
                    [void](Add-Delta $row 'consume_qpc' 'process_end_qpc' ($prefix+'consume_process_inclusive') $frequency)
                    [void](Add-Delta $row 'consume_qpc' 'adopt_qpc' ($prefix+'consume_adopt_inclusive') $frequency)
                }
            } elseif ($consume -gt 0 -or $validProof) { throw '未发布输入却带消费/成功证据' }
        } catch { $timeValid=$false; $phase.invalid_time++; Add-Issue ($hostName + ' input ' + $token + ': ' + $_.Exception.Message) }
        if (-not $supported) { $phase.unsupported++ }
        $landing=$false
        if ($validProof -and $timeValid) {
            try {
                if (-not $captureIdentityVerified -or -not $hostAvailable) { throw '最终进程/完成身份或 Host 可用性未验证，保留原始 proof 声明但不确认落地' }
                $proofKind=Number $row 'proof_kind'; $content=Number $row 'content_token'; $item=Number $row 'item_token'
                foreach ($field in @('workspace_id','page_id','scene_generation','raster_generation','output_generation')) { if ((Number $row $field) -eq 0) { throw "缺少 proof 身份: $field" } }
                foreach ($field in @('output_target','output_revision')) { [void](Number $row $field) }
                if (-not $supported -or -not $published -or $consume -eq 0 -or $phaseNumber -gt 2 -or $content -eq 0 -or @([long]1,[long]2) -notcontains $proofKind -or ($proofKind -eq 2 -and $item -eq 0) -or $row.outcome -ne 'confirmed_software_present') { throw '成功声明缺少真实内容 proof' }
                $facts=$frameIndex[$hostName+':'+$frameSerial]
                if (-not $facts -or -not $facts.success -or -not $facts.api -or $present -ne $facts.present -or $raster -gt $facts.end -or ($proofKind -eq 1 -and $raster -lt $facts.start) -or (Number $row 'output_target') -ne $facts.target -or (Number $row 'output_revision') -ne $facts.revision) { throw '过期/无贡献/失败/noop 或 frame/output 关联不符' }
                if ($present -eq 0 -or ($raster -gt 0 -and ($raster -lt $consume -or $present -lt $raster))) { throw 'landing 端点未知/逆序' }
                if ($proofKind -eq 1 -and $raster -eq 0) { throw 'Live 缺少 raster 端点' }
                if ($raster -gt 0) { $adopt=Number $row 'adopt_qpc'; if ($adopt -eq 0 -or $adopt -lt $consume -or $raster -lt $adopt) { throw 'raster 缺少同输入实际 Adopt 端点/顺序' } }
                if ($proofKind -eq 2) {
                    $stored=Number $row 'stored_qpc'
                    if ($stored -eq 0 -or $stored -lt $consume -or $stored -gt $present) { throw 'Stored 缺少实际 commit 端点/时间逆序' }
                    [void](Add-Delta $row 'consume_qpc' 'stored_qpc' ($prefix+'consume_store') $frequency)
                    [void](Add-Delta $row 'stored_qpc' 'present_return_qpc' ($prefix+'store_present') $frequency)
                }
                if ($raster -gt 0) {
                    [void](Add-Delta $row 'consume_qpc' 'raster_qpc' ($prefix+'consume_raster') $frequency)
                    [void](Add-Delta $row 'raster_qpc' 'present_return_qpc' ($prefix+'raster_present') $frequency)
                }
                [void](Add-Delta $row 'callback_entry_qpc' 'present_return_qpc' ($prefix+'callback_present') $frequency)
                [void](Add-Delta $row 'source_qpc' 'present_return_qpc' ($prefix+'source_present') $frequency)
                $landing=$true; $phase.confirmed++
            } catch { $phase.invalid_time++; Add-Issue ($hostName + ' input proof ' + $token + ': ' + $_.Exception.Message) }
        }
        if (-not $landing) { $phase.unconfirmed++ }
        $toolPrefix='tool_'+$tool+'_'+$phaseName+'_'
        if ($timeValid -and $published -and $consume -gt 0) { $toolPhase.consumed++; Add-Metric ($toolPrefix+'callback_consume') ([double]($consume-$entry)*1000.0/$frequency) }
        if ($landing) { $toolPhase.confirmed++; Add-Metric ($toolPrefix+'callback_present') ([double]($present-$entry)*1000.0/$frequency) } else {$toolPhase.unconfirmed++}
        if (-not $supported) { $toolPhase.unsupported++ }
        if (-not $timeValid -or ($validProof -and -not $landing)) { $totals.input_invalid++; $hostSummary.inputs_invalid++ }
        else { $totals.input_valid++; $hostSummary.inputs_valid++ }
    }
    $inputRequired=@('callback_token','phase','tablet_context_id','contact_id','device_type','packet_count','callback_entry_qpc','source_qpc','published_qpc','callback_end_qpc','publication_succeeded','callback_outcome','record_id','generation','sequence','admission_revision','consume_qpc','process_end_qpc','adopt_qpc','raster_qpc','stored_qpc','present_return_qpc','frame_serial','workspace_id','page_id','scene_generation','raster_generation','output_generation','output_target','output_revision','content_token','item_token','proof_kind','proof_supported','proof_valid','outcome')
    if ($lifecycleHost.collected) {$inputRequired+='invalidation_reason'}
    $inputRows=Csv-Rows (Join-Path $directory.FullName 'input-events.csv') $inputRequired $inputAction ([Math]::Max(0,$rowBudget-[int]$totals.input_csv_rows))
    $totals.input_csv_rows+=$inputRows
    if ($inputRows -ne [long]$session['inputs_retained']) { Add-Issue ($hostName + ': input CSV 行数与 retained 不符') }
    if ($lifecycleHost.collected -and $session['inputs_dropped'] -eq 0) {
        foreach ($key in $lifecycleHost.by_key.Keys) {
            # RTS（包括 RTS 鼠标）及未知来源仍须匹配真实 Down，Move/Up 不能代替。
            if ($lifecycleHost.by_key[$key].requires_rts -and -not $publishedKeys[$key]) {
                Add-Issue ($hostName+' 生命周期没有对应已发布Down: '+$key); $lifecycleHost.complete=$false; $inputLifecycle.coverage='partial'
            }
        }
    }
    [void]$lifecycleHost.Remove('by_key')
    $gpuAction={param($row)
        if ($null -eq $row) { $totals.gpu_invalid++; return }
        foreach ($field in @('frame_serial','device_epoch','frequency','geometry_begin','geometry_end','composite_begin','composite_end','readback_begin','readback_end')) { [void](Number $row $field) }; [void](Signed $row 'hresult')
        $status=[string]$row.status; Count-Key $gpuStatuses $status
        if (@('ready','pending','disjoint','query_failed','invalid','owner_stopped','device_replaced') -notcontains $status) { throw 'GPU status 不支持' }
        if ($hostSchema -eq 2) {
            foreach ($name in @('sample_id','loop_serial','candidate_index','marker_observed_mask','draw_calls_in_sample','geometry_draw_calls','composite_draw_calls','readback_calls','work_mask','cpu_begin_qpc','cpu_end_qpc','marker_clipped_mask','domain_candidate_index')) { [void](Number $row $name) }; [void](Flag $row 'frame_retained')
            if (@('first_work','periodic_work') -cnotcontains [string]$row.sampling_reason) { throw 'GPU sampling_reason 不支持' }
            if (@('frame','prior') -cnotcontains [string]$row.sampling_domain) {throw 'GPU sampling_domain 不支持'}
            if ($row.sampling_domain -eq 'prior') {
                if ((Number $row 'frame_serial') -ne 0 -or (Number $row 'loop_serial') -ne 0) {throw 'GPU prior伪绑定frame/loop'}
                $gpuCoverage.prior_samples++
                if ($status -eq 'ready') {
                    $priorFrequency=Number $row 'frequency';if ($priorFrequency -le 0) {throw 'prior GPU frequency无效'}
                    $priorDraw=$false
                    foreach ($stage in @('geometry','composite','readback')) {
                        $countName=$stage+'_draw_calls';if ($stage -eq 'readback') {$countName='readback_calls'};$pair=3;if ($stage -eq 'composite') {$pair=12};if ($stage -eq 'readback') {$pair=48}
                        if ((Number $row $countName) -gt 0 -and ((Number $row 'marker_observed_mask') -band $pair) -eq $pair) {if (Add-Delta $row ($stage+'_begin') ($stage+'_end') ('gpu_prior_'+$stage+'_command_interval') ([double]$priorFrequency)) {if ($stage -ne 'readback') {$priorDraw=$true}}}
                    }
                    if ($priorDraw) {$gpuCoverage.ready_prior_draw_segments++}
                }
                return
            }
        }
        if ($status -ne 'ready') { return }
        $freq=Number $row 'frequency'; $facts=$frameIndex[$hostName+':'+(Number $row 'frame_serial')]
        if ($freq -eq 0) { throw 'GPU frequency 无效' }
        if (-not $facts) {
            $hasMarker=$false; foreach ($name in @('geometry_begin','geometry_end','composite_begin','composite_end','readback_begin','readback_end')) { if ((Number $row $name) -gt 0) { $hasMarker=$true } }
            if (-not $hasMarker) { $totals.gpu_non_render_candidates++; $gpuCoverage.empty_work_samples++; return }
            $totals.gpu_unmatched++; $gpuCoverage.unmatched_samples++; Add-Issue ($hostName + ': GPU 有命令端点但没有匹配的保留帧'); return
        }
        if ((Number $row 'device_epoch') -ne $facts.epoch) { throw 'GPU frame/epoch 无效' }
        $actualDraws=$facts.draw_calls
        if ($hostSchema -eq 2) { $actualDraws=Number $row 'draw_calls_in_sample'; if (-not (Flag $row 'frame_retained')) { $gpuCoverage.unmatched_samples++; return }; if ((Number $row 'marker_clipped_mask') -gt 0) {$gpuCoverage.clipped_marker_samples++} }
        if ($actualDraws -eq 0 -or $facts.draw_calls -eq 0) { $gpuCoverage.empty_work_samples++ }
        $hasDrawMarker=$false
        foreach ($stage in @('geometry','composite','readback')) {
            $hasWork=$actualDraws -gt 0 -and $facts.draw_calls -gt 0
            if ($hostSchema -eq 2) {
                $countName=$stage+'_draw_calls'; if ($stage -eq 'readback') {$countName='readback_calls'}
                $hasWork=(Number $row $countName) -gt 0
                if ($stage -ne 'readback') {$hasWork=$hasWork -and $actualDraws -gt 0 -and $facts.draw_calls -gt 0}
                $pair=3; if ($stage -eq 'composite') {$pair=12}; if ($stage -eq 'readback') {$pair=48}
                if ($hasWork -and ((Number $row 'marker_observed_mask') -band $pair) -ne $pair) { $gpuCoverage.missing_marker_samples++; continue }
            }
            if (-not $hasWork) { $gpuCoverage.stage_without_work++; continue }
            if (Add-Delta $row ($stage+'_begin') ($stage+'_end') ('gpu_'+$stage+'_command_interval') ([double]$freq)) { $gpuCoverage[$stage+'_samples']++; if ($stage -ne 'readback') {$hasDrawMarker=$true} }
            else { $gpuCoverage.missing_marker_samples++ }
        }
        if ($hasDrawMarker) {
            $gpuCoverage.ready_draw_samples++
            if ($hostSchema -eq 1) {$gpuCoverage.legacy_inferred_samples++}
            $key=$hostName+':'+$facts.serial; if (-not $coveredGpuFrames.ContainsKey($key)) {$coveredGpuFrames[$key]=$true;$gpuCoverage.ready_draw_frames++}
            if ($null -eq $gpuCoverage.longest_covered_frame_work_ms -or $facts.work_ms -gt $gpuCoverage.longest_covered_frame_work_ms) {$gpuCoverage.longest_covered_frame_work_ms=$facts.work_ms}
        }
    }
    $gpuRequired=@('frame_serial','device_epoch','status','frequency','geometry_begin','geometry_end','composite_begin','composite_end','readback_begin','readback_end','hresult')
    if ($hostSchema -eq 2) {$gpuRequired+=@('sample_id','loop_serial','candidate_index','sampling_reason','marker_observed_mask','draw_calls_in_sample','geometry_draw_calls','composite_draw_calls','readback_calls','work_mask','cpu_begin_qpc','cpu_end_qpc','frame_retained','marker_clipped_mask','sampling_domain','domain_candidate_index')}
    $gpuRows=Csv-Rows (Join-Path $directory.FullName 'gpu.csv') $gpuRequired $gpuAction ([Math]::Max(0,$rowBudget-[int]$totals.gpu_rows))
    $totals.gpu_rows+=$gpuRows
    if ($hostSchema -eq 2) { Analyze-GraphicsHost $directory.FullName $hostName $session $frequency }
    [void]$hosts.Add($hostSummary)
}

if ($hosts.Count -eq 0) { Add-Issue '没有 Host 原始数据' }
foreach ($field in @('frames_dropped','inputs_dropped','receipts_dropped','proof_overflow','invalid_intervals','analysis_truncated','frames_invalid','input_invalid','gpu_invalid')) { if ($totals[$field] -gt 0) { Add-Issue ($field + '=' + $totals[$field] + '，结果为部分证据') } }
if ($completion -and $completion['export_status'] -is [Collections.IDictionary]) {
    foreach ($field in @('frames_seen','frames_retained','frames_dropped','inputs_seen','inputs_retained','inputs_dropped','receipts_seen','receipts_retained','receipts_dropped','proof_overflow')) {
        try { if ((Get-PerfJsonInteger $completion['export_status'] $field) -ne $totals[$field]) { Add-Issue ('completion 汇总不符: ' + $field) } } catch { Add-Issue $_.Exception.Message }
    }
    foreach ($field in @('lifecycle_seen','lifecycle_retained','lifecycle_dropped','admission_seen','admission_retained','admission_dropped')) {
        if ($completion['export_status'].ContainsKey($field) -or $inputLifecycle.coverage -ne 'not_collected') {try {if ((Get-PerfJsonInteger $completion['export_status'] $field) -ne $inputLifecycle[$field]) {Add-Issue ('completion 输入生命周期汇总不符: '+$field)}} catch {Add-Issue $_.Exception.Message}}
    }
    foreach ($field in @('graphics_calls_seen','graphics_calls_retained','graphics_calls_dropped','slow_graphics_calls_seen','slow_graphics_calls_retained','slow_graphics_calls_dropped','resources_seen','resources_retained','resources_dropped','graphics_group_calls_dropped','graphics_site_collisions')) {
        if ($completion['export_status'].ContainsKey($field)) {
            $mapped=$field.Replace('slow_graphics_calls','slow_calls').Replace('graphics_calls','calls').Replace('graphics_group_calls_dropped','group_calls_dropped').Replace('graphics_site_collisions','site_collisions')
            try {if ((Get-PerfJsonInteger $completion['export_status'] $field) -ne $graphics[$mapped]) {Add-Issue ('completion 图形明细汇总不符: '+$field)}} catch {Add-Issue $_.Exception.Message}
        }
    }
    try { if ((Get-PerfJsonInteger $completion['export_status'] 'host_runs') -ne $hosts.Count -or (Get-PerfJsonInteger $completion['export_status'] 'exported_host_runs') -ne $hosts.Count) { Add-Issue 'completion Host 导出计数不符' } } catch { Add-Issue $_.Exception.Message }
}
$distributions=@{}
foreach ($name in @('frame_work','render_frame_work','primary_render_frame_work','primary_render_owner_thread_cpu','selection_render_frame_work','ink_render_frame_work','present_api_frame_work','render_owner_thread_cpu','render_active_interval','render_successful_present_interval','graphics_frame_leaf','graphics_frame_unattributed','input_callback_gap','active_interval','successful_present_interval','owner_thread_cpu')) { $distributions[$name]=Distribution $metrics[$name] }
foreach ($name in $stageNames) { $distributions['cpu_'+$name]=Distribution $metrics['cpu_'+$name]; $distributions['render_cpu_'+$name]=Distribution $metrics['render_cpu_'+$name];$distributions['primary_render_cpu_'+$name]=Distribution $metrics['primary_render_cpu_'+$name] }
foreach ($name in $priorNames) { $distributions['cpu_prior_'+$name]=Distribution $metrics['cpu_prior_'+$name] }
foreach ($group in $toolPhases.Values) { $prefix='tool_'+$group.tool+'_'+$group.phase+'_'; $group.callback_consume=Distribution $metrics[$prefix+'callback_consume']; $group.callback_present=Distribution $metrics[$prefix+'callback_present'] }
foreach ($name in @('geometry','composite','readback')) { $distributions['gpu_'+$name+'_command_interval']=Distribution $metrics['gpu_'+$name+'_command_interval'];$distributions['gpu_prior_'+$name+'_command_interval']=Distribution $metrics['gpu_prior_'+$name+'_command_interval'] }
$nonRtsDown=[long]$inputLifecycle.dequeued_by_backend.pointer+[long]$inputLifecycle.dequeued_by_backend.win32_mouse
$nonRtsOnly=$nonRtsDown -gt 0 -and $nonRtsDown -eq $inputLifecycle.dequeued -and $totals.inputs_seen -eq 0 -and $totals.validation_issues -eq 0
foreach ($phaseName in @('Down','Move','Up','Cancelled')) {
    if (-not $phases.ContainsKey($phaseName)) { $phases[$phaseName]=@{callbacks=0L;packets=0L;published=0L;consumed=0L;confirmed=0L;unconfirmed=0L;unsupported=0L;invalid_time=0L;outcomes=@{}} }
    foreach ($part in @('callback_total','callback_publish','publish_consume','callback_consume','source_publish','source_consume','source_present','consume_process_inclusive','consume_adopt_inclusive','consume_raster','raster_present','consume_store','store_present','callback_present')) { $key='input_'+$phaseName+'_'+$part; $distributions[$key]=Distribution $metrics[$key] }
    $phases[$phaseName].consumed_of_published=$null; if ($phases[$phaseName].published -gt 0) {$phases[$phaseName].consumed_of_published=[double]$phases[$phaseName].consumed/$phases[$phaseName].published}
    $phases[$phaseName].published_not_consumed=$phases[$phaseName].published-$phases[$phaseName].consumed
    $phases[$phaseName].software_latency_reason=$null
    if ($nonRtsOnly) { $phases[$phaseName].software_latency_reason='不适用，本轮出队的 Down 均来自 Pointer 或 Win32 鼠标后端，无 RTS 回调延迟。' }
    elseif ($hasV5 -and $phases[$phaseName].callbacks -eq 0) { $phases[$phaseName].software_latency_reason='该阶段无 RTS 回调样本，延迟不可用。' }
    elseif ($phases[$phaseName].confirmed -eq 0) { $phases[$phaseName].software_latency_reason='没有可证明的真实内容成功 Present；查看 outcomes/unsupported/invalid_time；不能用 0 ms 替代' }
}
$joint=@{coverage='not_collected'}
if ($hasV5) {
    foreach ($source in $revisions.Keys) { if ($revisions[$source] -ne 5) { Add-Issue ($source+' 包版本与联合诊断声明不一致') } }
    if ($completion) {
        if ($completion['exit_code'] -ne 0 -or $completion['export_status'] -isnot [Collections.IDictionary]) { Add-Issue '包 5 最终进程退出码异常或缺少导出汇总' }
        foreach ($field in @('normal_shutdown','timeline_exported','timeline_dropped','samples_dropped')) {
            if ($completion[$field] -isnot [bool] -or $completion[$field] -ne (-not $field.EndsWith('_dropped'))) { Add-Issue ('完成记录异常 '+$field) }
        }
    }
    foreach ($item in $hosts) {
        try {
            $init=$item.initialization
            $initSeen=Get-PerfJsonInteger $init 'events_seen'; $initLost=Get-PerfJsonInteger $init 'events_dropped'
            if ($init['events'] -isnot [Collections.IList] -or $initLost -or $initSeen -ne $init['events'].Count) { throw '初始化事件有掉样或数量不一致' }
        } catch { Add-Issue ($item.host+' 初始化证据不完整 '+$_.Exception.Message) }
    }
    if ($identityRecord) {
        # 只从本地结果目录核对最终进程的日志副本，绝不访问回传包里记录的原始绝对路径。
        try {
            $name=[IO.Path]::GetFileName((Get-PerfJsonString $completion 'log_file'))
            if ($name -notmatch '^[0-9]{4}-[0-9]{2}-[0-9]{2}T[0-9]{2}-[0-9]{2}-[0-9]{2}(_[0-9]+)?[.]log$') { throw '最终进程未返回统一日志文件名' }
            $index=Read-PerfJson (Join-Path $CaptureRoot 'ordinary-log-index.json')
            $owners=@($index['files'] | Where-Object { $_['status'] -ceq 'copied_final_owner' })
            if ($owners.Count -ne 1 -or $owners[0]['name'] -cne $name) { throw '日志索引缺少最终进程记录或名称不符' }
            $bytes=Get-PerfJsonInteger $owners[0] 'bytes' 1 16777216
            $log=New-Object IO.FileInfo((Join-Path (Join-Path $CaptureRoot 'ordinary-logs') ('00-'+$name)))
            if (-not $log.Exists -or $log.Length -ne $bytes) { throw '本轮普通日志副本缺失或长度不符' }
        } catch { Add-Issue ('普通日志证据不完整 '+$_.Exception.Message) }
    }
    $joint=Analyze-JointDiagnostics
}
$status='complete'
if ($issues.Count -gt 0) { $status='incomplete' }
if ($completion -and $completion['status'] -eq 'failed') { $status='failed' }
if ($totals.frames_valid -eq 0 -and $status -eq 'complete') { $status='no_data' }
$hardware=$null
try { $hardware=Read-PerfJson (Join-Path $CaptureRoot 'hardware.json') } catch { $hardware=@{status='unavailable';reason='没有采集器硬件快照；软件实际环境见各 Host 初始化文件'} }
$recordedSession=[IO.Path]::GetFileName($CaptureRoot); if ($launch) { $recordedSession=[string]$launch['session_id'] }
$renderDistributions=@{}; foreach ($key in $renderGroups.Keys) {$g=$renderGroups[$key];$renderDistributions[$key]=@{output_target=$g.output_target;tool_mask=$g.tool_mask;device_epoch=$g.device_epoch;frames=$g.frames;work=Distribution $g.work;owner_cpu=Distribution $g.owner_cpu;active_interval=Distribution $g.active;successful_present_interval=Distribution $g.present}}
$matrixSummary=Analyze-ResourceMatrix $CaptureRoot $launch
$graphicsSummary=@{};foreach ($key in $graphics.Keys) {$graphicsSummary[$key]=$graphics[$key]};$graphicsSummary.groups=@($graphics.groups | Sort-Object -Property @{Expression={$_.total_ms};Descending=$true} | Select-Object -First 256);$graphicsSummary['groups_in_csv']=$graphics.groups.Count;$graphicsSummary['groups_json_limit']=256
$batchDistribution=Distribution $metrics['frame_consumed_batches'];$inputBatchCounts=@{unit='consumed_callback_batches_per_retained_owner_frame';frames=$batchDistribution.count;mean_batches=$batchDistribution.mean_ms;p50_batches=$batchDistribution.p50_ms;p95_batches=$batchDistribution.p95_ms;p99_batches=$batchDistribution.p99_ms;max_batches=$batchDistribution.max_ms;p99_reason=$batchDistribution.p99_reason}
# 只有整轮证据完整时才将缺少生命周期称为未出队，其他缺口保持未知。
if ($totals.validation_issues -gt 0) {$inputLifecycle.not_dequeued_with_complete_lifecycle=0;if ($inputLifecycle.coverage -eq 'collected') {$inputLifecycle.coverage='partial'}}
$summary=@{schema_version=2;capture_schema=$captureSchema;analyzer_revision=5;input_lifecycle=$inputLifecycle;input_batch_counts=$inputBatchCounts;graphics=$graphicsSummary;gpu_coverage=$gpuCoverage;render_groups=$renderDistributions;resource_matrix=$matrixSummary;status=$status;session_id=$recordedSession;capture_identity_verified=$captureIdentityVerified;generated_utc=[DateTime]::UtcNow.ToString('o');totals=$totals;distributions=$distributions;input_phases=$phases;input_tool_phases=$toolPhases;gpu_statuses=$gpuStatuses;hardware=$hardware;hosts=$hosts;issues=$issues;analysis_limits=@{hosts=$hostBudget;frames=$frameBudget;input_rows=$rowBudget;gpu_rows=$rowBudget;values_per_distribution=$metricBudget;tool_phase_groups=$(if ($hasV5) {44} else {40});csv_bytes=67108864;csv_line_chars=16384;issue_details=256;top_frames=100};percentile_method='nearest_rank_ceiling_n_times_p';p99_minimum_samples=1000;latency_boundary='RTS_callback_to_real_content_software_Present_return';stage_relationship='inclusive_nested_do_not_sum';normal_mode_evidence='disabled_path_contract 为静态声明；本报告不是正常模式性能实测'}
$summary.joint_diagnostics=$joint
Write-PerfJson (Join-Path $CaptureRoot 'summary.json') $summary

$report=New-Object Text.StringBuilder
[void]$report.AppendLine('# Draw3 与 UI3 联合性能诊断包 5 分析报告（兼容旧版）')
[void]$report.AppendLine('')
[void]$report.AppendLine('采集完整性：**' + $status + '**。这是数据完整性状态，不是性能 PASS。')
$settingsPath=Join-Path $CaptureRoot 'draw3-settings.json'
if ([IO.File]::Exists($settingsPath)) {
    try {
        $prefs=Read-PerfJson $settingsPath
        [void]$report.AppendLine('Draw3 启动偏好：'+$prefs['startup']['mode']+'，本轮首次写入兼容一：'+$prefs['initialized_compatibility']+'，退出保存偏好：'+$prefs['shutdown']['mode']+'（'+$prefs['shutdown']['status']+'）。')
        [void]$report.AppendLine('统一日志已复制：'+$prefs['log_copied']+'。选项快照见 draw3-settings.json，未保存项使用程序默认值。实际设备与上传策略见各 Host。')
    } catch { [void]$report.AppendLine('配置快照不可读。') }
}
if ($hasV5) { Append-JointReport $report $joint }
else { [void]$report.AppendLine('旧包未采集 UI3 与纠正时间线，不提供对应延迟或重叠结论。') }
[void]$report.AppendLine('帧分母 seen/retained/dropped：' + $totals.frames_seen + '/' + $totals.frames_retained + '/' + $totals.frames_dropped + '；CSV 有效/非法：' + $totals.frames_valid + '/' + $totals.frames_invalid + '。')
[void]$report.AppendLine('RTS callback 批次 seen/retained/dropped：' + $totals.inputs_seen + '/' + $totals.inputs_retained + '/' + $totals.inputs_dropped + '；receipt：' + $totals.receipts_seen + '/' + $totals.receipts_retained + '/' + $totals.receipts_dropped + '。一个 callback 可含多个原始包，生产既有策略只使用其最后包；包数在下表单列。')
[void]$report.AppendLine('软件 Present 尝试/API 尝试/S_OK：'+$totals.present_attempted+'/'+$totals.present_api_attempted+'/'+$totals.present_success+'；API 未成功 S_OK：'+$totals.present_failure+'（含非失败 HRESULT 的非 S_OK 状态 '+$totals.present_non_s_ok_status+'）；API 前准备失败：'+$totals.present_preparation_failure+'；无 API 且非失败的 noop：'+$totals.present_noop+'。')
[void]$report.AppendLine('')
[void]$report.AppendLine('| 指标 | 有效样本 | P50 ms | P95 ms | P99 ms | 最大 ms |')
[void]$report.AppendLine('|---|---:|---:|---:|---:|---:|')
foreach ($name in @('frame_work','render_frame_work','primary_render_frame_work','primary_render_owner_thread_cpu','selection_render_frame_work','ink_render_frame_work','present_api_frame_work','render_owner_thread_cpu','render_active_interval','render_successful_present_interval','graphics_frame_leaf','graphics_frame_unattributed','input_callback_gap','active_interval','successful_present_interval','owner_thread_cpu') + @($stageNames | ForEach-Object {'cpu_'+$_}) + @($priorNames | ForEach-Object {'cpu_prior_'+$_})) { $d=$distributions[$name]; [void]$report.AppendLine('| '+$name+' | '+$d.count+' | '+(Display-Number $d.p50_ms)+' | '+(Display-Number $d.p95_ms)+' | '+(Display-Number $d.p99_ms)+' | '+(Display-Number $d.max_ms)+' |') }
[void]$report.AppendLine('')
[void]$report.AppendLine('frame_work 是起止间工作墙钟时间，owner_thread_cpu 只含帧 owner 的 CPU 时间（不含所有 WARP worker），wait 是工作结束后的等待。geometry 包含 Modeler/上传/提交；ingress 与 model 段也可能嵌套；present 包含 ULW 子段。各段不可求和，未观察或非法段使用 null。活动/成功呈现间隔只连接同一 active_chain 的相邻有效帧，idle 后首帧断链，目标/epoch 改变也断开成功呈现间隔。')
[void]$report.AppendLine('分位数采用最近秩 ceil(N×p)，P99 只在至少 1000 个有效样本时显示。覆盖时长包括会话内部空闲，不用于把 idle 当作低 FPS；无输入或无成功呈现时没有相应延迟结论。')
[void]$report.AppendLine('cpu_prior_* 是 frame.start 之前的初始化/首笔前置工作，独立于 frame_work 与 owner_thread_cpu，不能加入帧总耗时。down_count/consumed_count 已含携入 prior 计数，不能再次求和。top-long-frames.csv 按 max(frame_work, 各有效 prior 阶段, 活动间隔, 成功呈现间隔)选最慢 100 个诊断样本，diagnostic_peak_ms 只是排序值，不是总耗时。')
[void]$report.AppendLine('')
if ($nonRtsDown -gt 0) {
    [void]$report.AppendLine('按实际启动的后端统计出队 Down，Pointer（含配套鼠标）'+[long]$inputLifecycle.dequeued_by_backend.pointer+'，Win32 鼠标兼容 '+[long]$inputLifecycle.dequeued_by_backend.win32_mouse+'。这些输入不适用 RTS 回调延迟，仍保留生命周期、消费计数和绘制帧证据。')
    [void]$report.AppendLine('')
}
[void]$report.AppendLine('| RTS 阶段 | callback 批次 | 原始包 | 发布 | 消费 | 确认内容呈现 | 未确认 | 不支持 proof | 非法时间/proof |')
[void]$report.AppendLine('|---|---:|---:|---:|---:|---:|---:|---:|---:|')
foreach ($phaseName in @('Down','Move','Up','Cancelled')) { $p=$phases[$phaseName]; [void]$report.AppendLine('| '+$phaseName+' | '+$p.callbacks+' | '+$p.packets+' | '+$p.published+' | '+$p.consumed+' | '+$p.confirmed+' | '+$p.unconfirmed+' | '+$p.unsupported+' | '+$p.invalid_time+' |') }
[void]$report.AppendLine('')
[void]$report.AppendLine('| 实际工具 | 阶段 | 批次 | 消费 | 确认呈现 | 消费 P95 ms | 成功呈现 P95 ms |')
[void]$report.AppendLine('|---|---|---:|---:|---:|---:|---:|')
foreach ($group in @($toolPhases.Values | Sort-Object tool,phase)) { [void]$report.AppendLine('| '+$group.tool+' | '+$group.phase+' | '+$group.callbacks+' | '+$group.consumed+' | '+$group.confirmed+' | '+(Display-Number $group.callback_consume.p95_ms)+' | '+(Display-Number $group.callback_present.p95_ms)+' |') }
[void]$report.AppendLine('')
[void]$report.AppendLine('| 输入延迟口径 | 有效样本 | P50 ms | P95 ms | P99 ms | 最大 ms |')
[void]$report.AppendLine('|---|---:|---:|---:|---:|---:|')
foreach ($phaseName in @('Down','Move','Up')) { foreach ($part in @('callback_total','callback_publish','publish_consume','callback_consume','source_publish','source_consume','source_present','consume_process_inclusive','consume_adopt_inclusive','consume_raster','raster_present','consume_store','store_present','callback_present')) { $key='input_'+$phaseName+'_'+$part; $d=$distributions[$key]; [void]$report.AppendLine('| '+$key+' | '+$d.count+' | '+(Display-Number $d.p50_ms)+' | '+(Display-Number $d.p95_ms)+' | '+(Display-Number $d.p99_ms)+' | '+(Display-Number $d.max_ms)+' |') } }
[void]$report.AppendLine('')
[void]$report.AppendLine('callback_total 为回调整段墙钟（包含等待/解码/发布），不是纯解码成本；source_* 为现有 source QPC 的流年龄口径，与 callback_* 分开，不能外推 RTS 之前的硬件时间。消费延迟可用于没有真实几何 proof 的工具；Laser/橡皮等不支持项不能补成 0 ms。process_end 可能晚于 adopt，它们是从 consume 起的独立包含段，不能串行相加。成功延迟只基于真实输入身份、内容 proof、同帧/输出事实及实际 API S_OK；失败/noop、过期身份、无贡献和缺失端点不算落地。Present 返回是软件完成边界，不是光学可见、屏幕扫描完成或触笔到光子延迟。生产 proof_valid 是内容链证据；CSV 还会复核可导出的 frame/output 身份，未导出的内部对象状态不能离线重建。')
[void]$report.AppendLine('')
[void]$report.AppendLine('真实绘制帧（draw_calls>0）：'+$gpuCoverage.draw_frames+'，工作 P50/P95/max ms='+ (Display-Number $distributions.render_frame_work.p50_ms)+' / '+(Display-Number $distributions.render_frame_work.p95_ms)+' / '+(Display-Number $distributions.render_frame_work.max_ms)+'；主画布/选择辅助/墨迹工具 Draw 帧='+$gpuCoverage.primary_draw_frames+'/'+$gpuCoverage.selection_draw_frames+'/'+$gpuCoverage.ink_draw_frames+'。全部 loop 的低成本分位数不能当实际绘制帧率。按输出目标/工具 mask/epoch 的分组及 owner CPU 见 summary.json/render_groups。render_active_interval 是当前 Draw 帧距前一个保留 owner 帧的条件分布；实际成功呈现间隔另列，均不直接命名 FPS。')
$mainWork=$distributions.primary_render_frame_work;$mainMap=$distributions.primary_render_cpu_upload_map;$mainCpu=$distributions.primary_render_owner_thread_cpu
if ($mainWork.count -gt 0) {
    $workTotal=$mainWork.mean_ms*$mainWork.count;$mapTotal=$null;$cpuTotal=$null
    if ($mainMap.count -gt 0) {$mapTotal=$mainMap.mean_ms*$mainMap.count};if ($mainCpu.count -gt 0) {$cpuTotal=$mainCpu.mean_ms*$mainCpu.count}
    [void]$report.AppendLine('主画布真实 Draw 帧工作合计 '+(Display-Number $workTotal)+' ms（'+$mainWork.count+' 帧）；已观察 UploadMap 合计 '+(Display-Number $mapTotal)+' ms（有效阶段 '+$mainMap.count+'）；owner CPU 合计 '+(Display-Number $cpuTotal)+' ms（有效 CPU '+$mainCpu.count+'）。未知阶段/CPU 未填零；可观察分母不同则不能称精确比例。')
    if ($workTotal -gt 0 -and $mainCpu.count -eq $mainWork.count) {[void]$report.AppendLine('同分母 owner CPU/工作墙钟比例 '+(Display-Number ($cpuTotal*100.0/$workTotal))+'%；它可提示调用期间 CPU 消耗，但不包含所有 WARP worker，也不能直接区分驱动内忙等、内存写入或调度。')}
}
[void]$report.AppendLine('GPU 有效 Draw 样本/不同绘制帧：'+$gpuCoverage.ready_draw_samples+'/'+$gpuCoverage.ready_draw_frames+'；空工作样本：'+$gpuCoverage.empty_work_samples+'；缺 marker：'+$gpuCoverage.missing_marker_samples+'；惰性开启截取 marker：'+$gpuCoverage.clipped_marker_samples+'；最慢已覆盖绘制帧工作 ms：'+(Display-Number $gpuCoverage.longest_covered_frame_work_ms)+'。')
if ($gpuCoverage.ready_draw_samples -eq 0) {[void]$report.AppendLine('**没有可验证的真实 Draw GPU 覆盖，不能评价 GPU 绘制成本或排除 shader。空循环的微小 timestamp 区间不进入 Draw 成本分布。**')}
[void]$report.AppendLine('GPU v2 每代优先 frame 域前 8 个真实图形工作候选，再每 8 项采样；prior 域前 4 项、再每 16 项采样，不消耗 frame 首批机会；v1 每 32 loop 采样，仅以 CPU draw_calls 对空循环过滤，缺少逐阶段实际 Draw 计数。两版均为 immediate-context 命令流区间，含 CPU 提交空隙；clipped marker 表示只观察到惰性开启后的截取段，不是 shader 纯执行。pending/disjoint/query_failed/缺失端点保持不可用。')
[void]$report.AppendLine('')
[void]$report.AppendLine('图形调用细项覆盖：'+$graphics.coverage+'；全部调用 seen/前缀 retained/dropped='+$graphics.calls_seen+'/'+$graphics.calls_retained+'/'+$graphics.calls_dropped+'；独立慢前缀 seen/retained/dropped='+$graphics.slow_calls_seen+'/'+$graphics.slow_calls_retained+'/'+$graphics.slow_calls_dropped+'；两份明细去重后='+$graphics.unique_detail_calls+'。')
[void]$report.AppendLine('')
[void]$report.AppendLine('| 调用位置 | 资源角色 | 操作 | 归属 | 全程调用/有效 | 总 ms | 最大 ms | 失败 | 明细样本 | 明细 P95 ms |')
[void]$report.AppendLine('|---|---|---|---|---:|---:|---:|---:|---:|---:|')
foreach ($g in @($graphics.groups | Sort-Object -Property @{Expression={$_.total_ms};Descending=$true} | Select-Object -First 20)) {[void]$report.AppendLine('| '+$g.site+' | '+$g.resource_role+' | '+$g.operation+' | '+$g.attribution+' | '+$g.calls_seen+'/'+$g.valid_calls+' | '+(Display-Number $g.total_ms)+' | '+(Display-Number $g.max_ms)+' | '+$g.failed_calls+' | '+$g.detail_samples+' | '+(Display-Number $g.detail_p95_ms)+' |')}
[void]$report.AppendLine('')
[void]$report.AppendLine('graphics-call-summary.csv 给出全程固定分组 count/total/max/fail/bytes，明细 P50/P95 仅针对有限前缀+慢前缀的去重样本，带慢样本选择偏向，不能当全会话分位数。frame-graphics-summary.csv 用逐帧固定 leaf 计量和原始区间并集分别解释覆盖；parent/nested、非法与 prior 不重复相加，缺测保持 null。top-long-graphics-calls.csv 保留最慢 100 调用、资源角色/代次/Map flags、原始行和关联帧。')
if ($graphics.coverage -eq 'not_collected_by_v1') {[void]$report.AppendLine('旧 v1 未采集 per-resource/Unmap/绑定/常量写入细项；可定位到已有阶段，不能从残差指定某个未测 API。')}
[void]$report.AppendLine('Down生命周期覆盖：'+$inputLifecycle.coverage+'；真实出队 '+$inputLifecycle.dequeued+'；已发布Down匹配生命周期 '+$inputLifecycle.published_down_with_lifecycle+'；未找到出队证据 '+$inputLifecycle.published_down_without_lifecycle_evidence+'（其中生命周期完整且正常导出 '+$inputLifecycle.not_dequeued_with_complete_lifecycle+'）。旧包未采集或容量掉样时，缺少记录不能证明未出队。')
[void]$report.AppendLine('| Down处理结果 | 数量 |')
[void]$report.AppendLine('|---|---:|')
foreach ($reason in @($inputLifecycle.reasons.Keys | Sort-Object)) {[void]$report.AppendLine('| '+$reason+' | '+$inputLifecycle.reasons[$reason]+' |')}
[void]$report.AppendLine('门禁变化来源：'+([Draw3PerfWire]::Json($inputLifecycle.gate_sources))+'；具体时刻、旧/新版本及基础/快捷操作/致命状态见 admission-events.csv。消费前门禁拒绝已在 input-lifecycle.csv 单列，不再从 published_not_consumed 推断拒绝原因。')
[void]$report.AppendLine('')
[void]$report.AppendLine('输入已发布未消费是生产覆盖/准入/合并链的观测，不等于诊断丢包。Down/Move/Up 的 consumed_of_published、published_not_consumed、callback 间隙及帧内实际消费批次数在 summary.json 中；采集掉样另列。')
[void]$report.AppendLine('保留 owner 帧内实际消费批次数 P50/P95/max='+ (Display-Number $inputBatchCounts.p50_batches)+' / '+(Display-Number $inputBatchCounts.p95_batches)+' / '+(Display-Number $inputBatchCounts.max_batches)+' 批/帧，分母 '+$inputBatchCounts.frames+'（包含已保留空循环）；这是计数，不是毫秒。')
[void]$report.AppendLine('')
[void]$report.AppendLine('独立资源对照矩阵：'+$matrixSummary.status+'；'+$matrixSummary.reason+'。成功/不可用/失败/超时等逐项见 resource-probes/matrix.json 和 resource-probe-comparison.csv。该矩阵在正式产品退出后单独离屏运行，不是生产路径重放。')
[void]$report.AppendLine('仅同 profile/资源大小/写入量/迭代且身份验证成功的 HW/WARP measure 样本可比较。48B 常量的 production_field_stores 实际写 36B，memcpy/volatile 写 48B（含 padding），跨写法不能当成等写入量对照；冷轮与 warmup 分开保留。WARP 更快只能作为 backend 敏感候选，不能单凭它认定驱动 bug 或替换产品策略。')
Append-ResourceMatrixReport $report $matrixSummary
[void]$report.AppendLine('')
[void]$report.AppendLine('可优先检查的线索（相关因素，不直接认定硬件型号为原因）：')
$slow=@($longFrames | Where-Object {$_.work_ms -ge 50})
$priorSlow=@($longFrames | Where-Object {$null -ne $_.prior_peak_ms -and $_.prior_peak_ms -ge 50 -and $_.prior_peak_ms -gt $_.work_ms})
$gapSlow=@($longFrames | Where-Object {($null -ne $_.active_interval_ms -and $_.active_interval_ms -ge 50 -and $_.active_interval_ms -gt $_.work_ms) -or ($null -ne $_.successful_present_interval_ms -and $_.successful_present_interval_ms -ge 50 -and $_.successful_present_interval_ms -gt $_.work_ms)})
if ($priorSlow.Length -gt 0) { [void]$report.AppendLine('- 有 '+$priorSlow.Length+' 个样本的首笔/前置阶段超过工作帧成本且 ≥50 ms。优先查看 prior Modeler Reset/Update/Ingress、输入 callback/consume/Present 链；不要把首笔初始化时间遗漏或加到其他帧。') }
if ($gapSlow.Length -gt 0) { [void]$report.AppendLine('- 有 '+$gapSlow.Length+' 个保留候选的活动/成功呈现间隔 ≥50 ms 且大于该帧工作时间。对照前后帧工作、输入与原始等待阶段；deadline/idle wait 归工作结束后的前一帧，间隔异常不能单凭当前帧推定为调度或某个硬件型号的原因。') }
if ($distributions.frame_work.max_ms -lt 50 -or $null -eq $distributions.frame_work.max_ms) { [void]$report.AppendLine('- 没有工作时间达到 50 ms 的有效帧；这不保证尾延迟稳定，请同时看样本量、活动间隔和输入 P95。') }
else {
    $presentHeavy=@($slow | Where-Object {$null -ne $_.present_ms -and $_.present_ms -ge $_.work_ms*0.5}).Length
    $geometryHeavy=@($slow | Where-Object {$null -ne $_.geometry_ms -and $_.geometry_ms -ge $_.work_ms*0.5}).Length
    [void]$report.AppendLine('- 最慢 100 个诊断候选中的工作时间 ≥50 ms 帧：'+$slow.Length+'；present 至少占工作时间一半：'+$presentHeavy+'；geometry 至少占一半：'+$geometryHeavy+'。用 top-long-frames.csv 对照 ULW Map/行拷贝、Modeler、命令、输入数量及设备 epoch。50 ms 是描述阈值。')
}
foreach ($hostRecord in $hosts) {
    $hostStatus='unavailable'; if ($hostRecord.session) { $hostStatus=[string]$hostRecord.session['status'] }
    [void]$report.AppendLine('- '+$hostRecord.host+' 保留前缀覆盖墙钟 ms：'+(Display-Number $hostRecord.coverage_ms)+'；初始化 status：'+$hostStatus+'。')
    if ($hostRecord.initialization) {
        [void]$report.AppendLine('  实际 driver_type='+$hostRecord.initialization['actual_driver_type']+'，presenter_mode='+$hostRecord.initialization['presenter_mode']+'，adapter_available='+$hostRecord.initialization['adapter_available']+'，adapter='+$hostRecord.initialization['adapter_description']+'，feature_level='+$hostRecord.initialization['feature_level']+'。实际设备来自软件；hardware.json 的 WMI 是测试前快照。')
        $policy=$hostRecord.initialization['structured_upload_policy'];if (-not $policy) {$policy='不可用（旧包或未到资源初始化）'}
        [void]$report.AppendLine('  绘图硬件加速请求='+[string]$hostRecord.initialization['hardware_acceleration_requested']+'，兆芯兼容请求='+[string]$hostRecord.initialization['zhaoxin_compatibility_requested']+'，兼容实际启用='+[string]$hostRecord.initialization['zhaoxin_compatibility_effective']+'，大型资源实际上传='+$policy+'，原因='+[string]$hostRecord.initialization['zhaoxin_compatibility_reason']+'，策略识别adapter可用='+[string]$hostRecord.initialization['upload_policy_adapter_available']+'。空白表示未采集，不能按默认值推断。')
        $dpi=$hostRecord.initialization['target_effective_dpi']; if ($null -eq $dpi -or [double]$dpi -le 0) { $dpi=$null }
        [void]$report.AppendLine('  实际目标 DPI='+ (Display-Number $dpi)+'，显示快照 generation='+$hostRecord.initialization['display_snapshot_generation']+'，topology='+$hostRecord.initialization['display_topology']+'，像素尺寸='+$hostRecord.initialization['display_pixel_width']+'×'+$hostRecord.initialization['display_pixel_height']+'，Modeler DPI scale='+$hostRecord.initialization['model_dpi_scale']+'，目标 FPS='+$hostRecord.initialization['target_fps']+'。这是输出的实际上下文快照，不能证明每个历史帧配置相同。')
        [void]$report.AppendLine('')
        [void]$report.AppendLine('| 初始化阶段 | CPU 墙钟 ms | succeeded | HRESULT |')
        [void]$report.AppendLine('|---|---:|---|---:|')
        foreach ($event in $hostRecord.initialization['events']) {
            $duration=$null
            try { $a=Number $event 'start_qpc'; $b=Number $event 'end_qpc'; if ($a -gt 0 -and $b -ge $a) { $duration=[double]($b-$a)*1000.0/[double]$hostRecord.session['qpc_frequency'] } } catch { }
            [void]$report.AppendLine('| '+[string]$event['stage']+' | '+(Display-Number $duration)+' | '+[string]$event['succeeded']+' | '+[string]$event['hresult']+' |')
        }
    }
}
[void]$report.AppendLine('')
[void]$report.AppendLine('硬件快照查询状态：')
if ($hardware['queries']) { foreach ($query in $hardware['queries']) { [void]$report.AppendLine('- '+$query['query']+'：'+$query['status']+'；字段错误数 '+$query['errors'].Count+'，逐项原因见 hardware.json。') } }
else { [void]$report.AppendLine('- '+[string]$hardware['reason']) }
[void]$report.AppendLine('- 未导出的软件实际刷新率/显示字段保持不可用，不能用 WMI 逻辑 DPI/控制器模式补成实际目标；软件已有字段见各 Host 初始化快照，逐帧画布宽高见 frames.csv。')
[void]$report.AppendLine('')
[void]$report.AppendLine('完整性与限制：')
if ($issues.Count -eq 0) { [void]$report.AppendLine('- 原始文件和计数验证完成；无需据此推断真实 Win7/兆芯或其他目标设备已在本机验证。') }
foreach ($issue in $issues) { [void]$report.AppendLine('- '+[string]$issue) }
[void]$report.AppendLine('- 分析最多 16 Host、65536 帧、262144 输入/GPU 行及每分布 262144 数值，逐行读取 CSV；达到界限会标部分证据。采集容量耗尽或进程崩溃可能丢失内存中未导出的样本。')
[void]$report.AppendLine('- 统计仅代表保留的有效采样前缀。若容量已满，后半程帧与输入没有完整覆盖，掉样后的间歇卡顿不能由这里的分位数排除。Stored Up 主链为 consume→stored commit→Present；它可没有本输入的 Live raster，不能用旧 Down/Move 的 raster 补值。')
[void]$report.AppendLine('- normal_mode/disabled_path_contract 字段只是静态合同声明；本报告没有正常模式实际性能观测。')
[IO.File]::WriteAllText((Join-Path $CaptureRoot 'report.md'),$report.ToString(),(New-Object Text.UTF8Encoding($true)))
$topPath=Join-Path $CaptureRoot 'top-long-frames.csv'
$columns=@('host','frame_serial','work_ms','diagnostic_peak_ms','prior_peak_ms','active_interval_ms','successful_present_interval_ms','geometry_ms','present_ms','control_ms','model_update_ms','model_predict_ms','ulw_map_ms','ulw_rows_ms','ulw_update_ms','deadline_wait_ms','idle_wait_ms','present_succeeded','present_hresult','present_mode','output_target','reason_flags','tool_mask','physical_before','physical_after','consumed_count','command_count','width','height','upload_bytes','draw_calls','map_calls','upload_map_ms','upload_copy_ms','draw_submit_ms','map_failures','device_epoch','graphics_leaf_ms','graphics_unattributed_ms','detail_union_ms','top_graphics_calls')
foreach ($name in $priorNames) {$columns+=('prior_'+$name+'_ms')}
foreach ($name in @('upload_bytes','draw_calls','map_calls','down_count','consumed_count','tool_mask')) {$columns+=('prior_'+$name)}
$writer=New-Object IO.StreamWriter($topPath,$false,(New-Object Text.UTF8Encoding($true)))
try { $writer.WriteLine(($columns -join ',')); foreach ($item in @($longFrames | Sort-Object -Property @{Expression={$_.diagnostic_peak_ms};Descending=$true})) { $cells=@(); foreach ($column in $columns) { $v=$item[$column]; if ($v -is [double]) { $v=$v.ToString('R',[Globalization.CultureInfo]::InvariantCulture) }; $cells+=(Csv-Cell $v) }; $writer.WriteLine(($cells -join ',')) } }
finally { $writer.Dispose() }
Write-GraphicsAnalysisFiles $CaptureRoot
Write-Host ('分析状态: '+$status+'；报告: '+(Join-Path $CaptureRoot 'report.md'))
if ($status -eq 'complete') { exit 0 }; exit 2
