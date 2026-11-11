[CmdletBinding()]
param()

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$repoRoot = [IO.Path]::GetFullPath((Split-Path -Parent $PSScriptRoot))
$analyzer = Join-Path $PSScriptRoot 'Analyze-CharacterSurfaceTrace.ps1'
$fixture = Join-Path $repoRoot 'tests\fixtures\character-surface-trace.log'
$hooksSource = Join-Path $repoRoot 'src\Hooks.cpp'

function Assert-Surface([bool] $Condition, [string] $Message) {
    if (-not $Condition) {
        throw "Character-surface trace analyzer test failed: $Message"
    }
}

function Invoke-Case([string] $Text, [string] $Name, [string] $Root) {
    $log = Join-Path $Root "$Name.log"
    $json = Join-Path $Root "$Name.json"
    [IO.File]::WriteAllText($log, $Text, [Text.UTF8Encoding]::new($false))
    & $analyzer -LogPath $log -OutputPath $json | Out-Null
    return [IO.File]::ReadAllText($json) | ConvertFrom-Json
}

$temporaryRoot = Join-Path ([IO.Path]::GetTempPath()) (
    'SPatch-CharacterSurfaceTraceAnalyzer-' + [Guid]::NewGuid().ToString('N'))
[void] [IO.Directory]::CreateDirectory($temporaryRoot)
try {
    $hooksText = [IO.File]::ReadAllText($hooksSource)
    Assert-Surface (
        $hooksText.Contains(
            'decision_sampled=%u velocity_valid=%u speed=%.9g run_speed_threshold=%.9g combat_valid=%u combat=%u vehicle_state_valid=%u in_vehicle=%u velocity_candidate=%u exerting=%u')) `
        'the production logger emits the complete current exertion contract'

    $fixtureText = [IO.File]::ReadAllText($fixture)
    $baseline = Invoke-Case $fixtureText 'baseline' $temporaryRoot
    $baselineFightMaximum = @(
        $baseline.inference.eligible_channel_maxima |
            Where-Object { $_.line -eq 2 })[0]
    $baselineFightRecord = @(
        $baseline.observed.records |
            Where-Object { $_.line -eq 2 })[0]
    Assert-Surface (
        $baseline.schema_version -eq 1 -and
        $baseline.observed.record_count -eq 4 -and
        @($baseline.observed.malformed_lines).Count -eq 0 -and
        @($baseline.observed.missing_channel_lines).Count -eq 0 -and
        @($baseline.inference.scenario_lines.dry_fight).Count -eq 1 -and
        @($baseline.inference.scenario_lines.rain).Count -eq 1 -and
        @($baseline.inference.scenario_lines.swim).Count -eq 1 -and
        @($baseline.inference.scenario_lines.unclassified).Count -eq 1 -and
        @($baseline.inference.unavailable_for_inference_lines).Count -eq 0 -and
        @($baseline.inference.eligible_channel_maxima).Count -eq 4 -and
        @($baseline.validation.copied_unavailable_lines).Count -eq 4 -and
        @($baseline.validation.unsupported_copied_causal_lines).Count -eq 0 -and
        @($baseline.validation.invalid_water_event_lines).Count -eq 0 -and
        @($baseline.validation.aggregate_finite_zero_lines).Count -eq 0 -and
        @($baseline.validation.nonfinite_noncausal_lines).Count -eq 0 -and
        @($baseline.validation.consumer_noncausal_lines).Count -eq 4 -and
        @($baseline.inference.exertion.legacy_exertion_telemetry_lines).Count -eq 4 -and
        @($baseline.inference.exertion.vehicle_speed_gated_lines).Count -eq 0 -and
        @($baseline.validation.exertion_decision_mismatch_lines).Count -eq 0 -and
        $baselineFightMaximum.wetness -eq 0.0 -and
        $baselineFightMaximum.sweat -eq 0.8 -and
        $baselineFightMaximum.basis -eq 'component_and_staged_only' -and
        $baselineFightRecord.values.consumer_causal -eq 0 -and
        $baselineFightRecord.values.consumer_wetness -eq 1.0 -and
        $baselineFightRecord.raw_noncausal.consumer_wetness -eq '1.000' -and
        $baselineFightRecord.noncausal_validity.consumer_wetness_finite -eq 1 -and
        @($baseline.inference.cross_channel_candidates.wetness_during_dry_fight_lines).Count -eq 0 -and
        @($baseline.inference.cross_channel_candidates.sweat_without_combat_rain_or_swim_lines).Count -eq 0 -and
        $baseline.inference.cross_channel_semantics.wetness_during_dry_fight_lines -eq
            'anomaly_candidate_from_causal_surface_channels' -and
        $baseline.inference.cross_channel_semantics.sweat_without_combat_rain_or_swim_lines -eq
            'observation_only_noncausal' -and
        $baseline.validation.has_anomalies -eq 0) `
        'baseline separates observed records from dry-fight, rain, and swim inference'

    $malformedText = $fixtureText.Replace('component_wetness=0.600', 'component_wetness=not-a-number')
    Assert-Surface ($malformedText -cne $fixtureText) 'malformed mutation applied'
    $malformed = Invoke-Case $malformedText 'malformed' $temporaryRoot
    Assert-Surface (
        $malformed.observed.record_count -eq 3 -and
        @($malformed.observed.malformed_lines).Count -eq 1 -and
        $malformed.validation.has_anomalies -eq 1) `
        'malformed numeric telemetry is rejected'

    $missingText = $fixtureText.Replace(' copied_causal=0 finite=1 velocity_valid=1 speed=0.000 combat_valid=1 combat=1', ' finite=1 velocity_valid=1 speed=0.000 combat_valid=1 combat=1')
    Assert-Surface ($missingText -cne $fixtureText) 'missing-channel mutation applied'
    $missing = Invoke-Case $missingText 'missing-channel' $temporaryRoot
    Assert-Surface (
        $missing.observed.record_count -eq 3 -and
        @($missing.observed.missing_channel_lines).Count -eq 1 -and
        $missing.validation.has_anomalies -eq 1) `
        'missing copied availability channel is rejected'

    $falseConsumerCausalText = $fixtureText.Replace(
        'consumer_wetness=1.000 consumer_sweat=0.800',
        'consumer_causal=1 consumer_wetness=1.000 consumer_sweat=0.800')
    Assert-Surface ($falseConsumerCausalText -cne $fixtureText) `
        'false consumer-causal mutation applied'
    $falseConsumerCausal = Invoke-Case `
        $falseConsumerCausalText 'false-consumer-causal' $temporaryRoot
    Assert-Surface (
        $falseConsumerCausal.observed.record_count -eq 3 -and
        @($falseConsumerCausal.observed.malformed_lines).Count -eq 1 -and
        $falseConsumerCausal.validation.has_anomalies -eq 1) `
        'pre-bridge consumer slots cannot be promoted to causal telemetry'

    $fixtureLines = @($fixtureText -split "`r?`n" | Where-Object { $_ -ne '' })

    $modernOnFoot = $fixtureLines[0].Replace(
        'velocity_valid=1 speed=0.000 combat_valid=1 combat=0',
        'decision_sampled=1 velocity_valid=1 speed=8.000 run_speed_threshold=2.500 combat_valid=1 combat=0 vehicle_state_valid=1 in_vehicle=0 velocity_candidate=1 exerting=1')
    $modernDriving = $fixtureLines[0].Replace(
        'velocity_valid=1 speed=0.000 combat_valid=1 combat=0',
        'decision_sampled=1 velocity_valid=1 speed=28.000 run_speed_threshold=2.500 combat_valid=1 combat=0 vehicle_state_valid=1 in_vehicle=1 velocity_candidate=1 exerting=0')
    $modernDrivingCombat = $fixtureLines[0].Replace(
        'velocity_valid=1 speed=0.000 combat_valid=1 combat=0',
        'decision_sampled=1 velocity_valid=1 speed=28.000 run_speed_threshold=2.500 combat_valid=1 combat=1 vehicle_state_valid=1 in_vehicle=1 velocity_candidate=1 exerting=1')
    $modernVehicleUnknown = $fixtureLines[0].Replace(
        'velocity_valid=1 speed=0.000 combat_valid=1 combat=0',
        'decision_sampled=1 velocity_valid=1 speed=28.000 run_speed_threshold=2.500 combat_valid=1 combat=0 vehicle_state_valid=0 in_vehicle=0 velocity_candidate=1 exerting=0')
    $modernText = @(
        $modernOnFoot,
        $modernDriving,
        $modernDrivingCombat,
        $modernVehicleUnknown) -join "`n"
    $modern = Invoke-Case $modernText 'modern-exertion' $temporaryRoot
    Assert-Surface (
        $modern.observed.record_count -eq 4 -and
        @($modern.observed.missing_channel_lines).Count -eq 0 -and
        @($modern.inference.exertion.legacy_exertion_telemetry_lines).Count -eq 0 -and
        @($modern.inference.exertion.legacy_exertion_contract_lines).Count -eq 0 -and
        @($modern.inference.exertion.unsampled_decision_lines).Count -eq 0 -and
        @($modern.inference.exertion.vehicle_gate_unavailable_lines).Count -eq 1 -and
        @($modern.inference.exertion.vehicle_speed_candidate_lines).Count -eq 4 -and
        @($modern.inference.exertion.vehicle_speed_gated_lines).Count -eq 1 -and
        @($modern.inference.exertion.on_foot_speed_exertion_lines).Count -eq 1 -and
        @($modern.inference.exertion.vehicle_combat_override_lines).Count -eq 1 -and
        @($modern.validation.exertion_decision_mismatch_lines).Count -eq 0 -and
        $modern.validation.has_anomalies -eq 0) `
        'modern exertion telemetry distinguishes on-foot, gated vehicle, combat override, and unavailable predicates'

    $legacyDecision = Invoke-Case ($fixtureLines[0].Replace(
            'velocity_valid=1 speed=0.000 combat_valid=1 combat=0',
            'velocity_valid=1 speed=28.000 combat_valid=1 combat=0 vehicle_state_valid=1 in_vehicle=1 velocity_candidate=1 exerting=0')) `
        'legacy-decision-contract' $temporaryRoot
    Assert-Surface (
        $legacyDecision.observed.record_count -eq 1 -and
        @($legacyDecision.inference.exertion.legacy_exertion_contract_lines).Count -eq 1 -and
        @($legacyDecision.inference.exertion.vehicle_speed_candidate_lines).Count -eq 0 -and
        @($legacyDecision.validation.exertion_decision_mismatch_lines).Count -eq 0 -and
        $legacyDecision.validation.has_anomalies -eq 0) `
        'the older four-field decision tuple remains readable but cannot satisfy current acceptance'

    $unsampled = Invoke-Case ($fixtureLines[0].Replace(
            'velocity_valid=1 speed=0.000 combat_valid=1 combat=0',
            'decision_sampled=0 velocity_valid=0 speed=0.000 run_speed_threshold=0.000 combat_valid=0 combat=0 vehicle_state_valid=0 in_vehicle=0 velocity_candidate=0 exerting=0')) `
        'unsampled-exertion' $temporaryRoot
    Assert-Surface (
        $unsampled.observed.record_count -eq 1 -and
        @($unsampled.inference.exertion.unsampled_decision_lines).Count -eq 1 -and
        @($unsampled.inference.exertion.vehicle_speed_candidate_lines).Count -eq 0 -and
        @($unsampled.validation.exertion_decision_mismatch_lines).Count -eq 0 -and
        $unsampled.validation.has_anomalies -eq 0) `
        'an unsampled all-zero decision is retained but cannot prove availability'

    $thresholdMismatch = Invoke-Case (
        $modernOnFoot.Replace('run_speed_threshold=2.500',
                              'run_speed_threshold=9.000')) `
        'threshold-mismatch' $temporaryRoot
    Assert-Surface (
        @($thresholdMismatch.validation.exertion_decision_mismatch_lines).Count -eq 1 -and
        $thresholdMismatch.validation.has_anomalies -eq 1) `
        'the analyzer recomputes velocity candidacy from speed and threshold'

    $idleZeroThreshold = Invoke-Case ($fixtureLines[0].Replace(
            'velocity_valid=1 speed=0.000 combat_valid=1 combat=0',
            'decision_sampled=1 velocity_valid=1 speed=0.000 run_speed_threshold=0.000 combat_valid=1 combat=0 vehicle_state_valid=0 in_vehicle=0 velocity_candidate=0 exerting=0')) `
        'idle-zero-threshold' $temporaryRoot
    Assert-Surface (
        @($idleZeroThreshold.inference.exertion.vehicle_speed_candidate_lines).Count -eq 0 -and
        @($idleZeroThreshold.validation.exertion_decision_mismatch_lines).Count -eq 0 -and
        $idleZeroThreshold.validation.has_anomalies -eq 0) `
        'a zero threshold still rejects exactly idle speed'

    $justBelowThreshold = Invoke-Case ($fixtureLines[0].Replace(
            'velocity_valid=1 speed=0.000 combat_valid=1 combat=0',
            'decision_sampled=1 velocity_valid=1 speed=2.49999976 run_speed_threshold=2.5 combat_valid=1 combat=0 vehicle_state_valid=0 in_vehicle=0 velocity_candidate=0 exerting=0')) `
        'just-below-threshold' $temporaryRoot
    $atThreshold = Invoke-Case ($fixtureLines[0].Replace(
            'velocity_valid=1 speed=0.000 combat_valid=1 combat=0',
            'decision_sampled=1 velocity_valid=1 speed=2.5 run_speed_threshold=2.5 combat_valid=1 combat=0 vehicle_state_valid=1 in_vehicle=0 velocity_candidate=1 exerting=1')) `
        'at-threshold' $temporaryRoot
    $justAboveThreshold = Invoke-Case ($fixtureLines[0].Replace(
            'velocity_valid=1 speed=0.000 combat_valid=1 combat=0',
            'decision_sampled=1 velocity_valid=1 speed=2.50000024 run_speed_threshold=2.5 combat_valid=1 combat=0 vehicle_state_valid=1 in_vehicle=0 velocity_candidate=1 exerting=1')) `
        'just-above-threshold' $temporaryRoot
    Assert-Surface (
        @($justBelowThreshold.inference.exertion.vehicle_speed_candidate_lines).Count -eq 0 -and
        @($justBelowThreshold.validation.exertion_decision_mismatch_lines).Count -eq 0 -and
        @($atThreshold.inference.exertion.vehicle_speed_candidate_lines).Count -eq 1 -and
        @($atThreshold.validation.exertion_decision_mismatch_lines).Count -eq 0 -and
        @($justAboveThreshold.inference.exertion.vehicle_speed_candidate_lines).Count -eq 1 -and
        @($justAboveThreshold.validation.exertion_decision_mismatch_lines).Count -eq 0) `
        'round-trip telemetry preserves just-below, equal, and just-above threshold decisions'

    $vehicleCombatUnknown = Invoke-Case (
        $modernDriving.Replace('combat_valid=1', 'combat_valid=0')) `
        'vehicle-combat-unknown' $temporaryRoot
    Assert-Surface (
        @($vehicleCombatUnknown.inference.exertion.vehicle_speed_gated_lines).Count -eq 0 -and
        @($vehicleCombatUnknown.validation.exertion_decision_mismatch_lines).Count -eq 0) `
        'isolated vehicle-gate acceptance requires a valid negative combat sample'

    $partialExertion = Invoke-Case (
        $modernOnFoot.Replace(' exerting=1', '')) 'partial-exertion' $temporaryRoot
    Assert-Surface (
        $partialExertion.observed.record_count -eq 0 -and
        @($partialExertion.observed.missing_channel_lines).Count -eq 1 -and
        $partialExertion.validation.has_anomalies -eq 1) `
        'partial optional exertion telemetry is rejected'

    $mismatchedExertion = Invoke-Case (
        $modernDriving.Replace(' exerting=0', ' exerting=1')) `
        'mismatched-exertion' $temporaryRoot
    Assert-Surface (
        $mismatchedExertion.observed.record_count -eq 1 -and
        @($mismatchedExertion.validation.exertion_decision_mismatch_lines).Count -eq 1 -and
        $mismatchedExertion.validation.has_anomalies -eq 1) `
        'vehicle-speed exertion that bypasses the gate is rejected'

    foreach ($flag in @('component_valid', 'render_valid', 'combat_valid', 'velocity_valid')) {
        $invalidLines = @($fixtureLines)
        $invalidLines[1] = $invalidLines[1].Replace("$flag=1", "$flag=0")
        Assert-Surface ($invalidLines[1] -cne $fixtureLines[1]) "$flag zero mutation applied"
        $invalid = Invoke-Case ($invalidLines -join "`n") "unavailable-$flag" $temporaryRoot
        Assert-Surface (
            $invalid.observed.record_count -eq 4 -and
            @($invalid.inference.unavailable_for_inference_lines).Count -eq 1 -and
            @($invalid.inference.unavailable_for_inference_lines)[0] -eq 2 -and
            @($invalid.inference.scenario_lines.dry_fight).Count -eq 0 -and
            @($invalid.inference.eligible_channel_maxima).Count -eq 3 -and
            @($invalid.inference.cross_channel_candidates.wetness_during_dry_fight_lines).Count -eq 0 -and
            @($invalid.inference.cross_channel_candidates.sweat_without_combat_rain_or_swim_lines).Count -eq 0) `
            "$flag zero remains raw observation but is excluded from inference and maxima"
    }

    $aggregateFiniteLines = @($fixtureLines)
    $aggregateFiniteLines[1] = $aggregateFiniteLines[1].Replace(
        ' finite=1 velocity_valid=1',
        ' finite=0 velocity_valid=1')
    Assert-Surface ($aggregateFiniteLines[1] -cne $fixtureLines[1]) 'aggregate finite zero mutation applied'
    $aggregateFinite = Invoke-Case ($aggregateFiniteLines -join "`n") 'aggregate-finite-zero' $temporaryRoot
    Assert-Surface (
        $aggregateFinite.observed.record_count -eq 4 -and
        @($aggregateFinite.observed.malformed_lines).Count -eq 0 -and
        @($aggregateFinite.inference.unavailable_for_inference_lines).Count -eq 0 -and
        @($aggregateFinite.inference.eligible_channel_maxima).Count -eq 4 -and
        @($aggregateFinite.validation.aggregate_finite_zero_lines).Count -eq 1 -and
        @($aggregateFinite.validation.aggregate_finite_zero_lines)[0] -eq 2 -and
        $aggregateFinite.validation.has_anomalies -eq 0) `
        'legacy aggregate finite flag is observed but cannot suppress finite causal channels'

    $nonfiniteRawLines = @($fixtureLines)
    $nonfiniteRawLines[1] = $nonfiniteRawLines[1].Replace(
        ' finite=1 velocity_valid=1',
        ' finite=0 velocity_valid=1').Replace(
        'consumer_wetness=1.000 consumer_sweat=0.800 copied_wetness=0.000 copied_sweat=0.000',
        'consumer_wetness=NaN consumer_sweat=0.800 copied_wetness=0.000 copied_sweat=Infinity')
    Assert-Surface ($nonfiniteRawLines[1] -cne $fixtureLines[1]) 'nonfinite noncausal mutation applied'
    $nonfiniteRaw = Invoke-Case ($nonfiniteRawLines -join "`n") 'nonfinite-noncausal' $temporaryRoot
    $nonfiniteFightMaximum = @(
        $nonfiniteRaw.inference.eligible_channel_maxima |
            Where-Object { $_.line -eq 2 })[0]
    $nonfiniteFightRecord = @(
        $nonfiniteRaw.observed.records |
            Where-Object { $_.line -eq 2 })[0]
    Assert-Surface (
        $nonfiniteRaw.observed.record_count -eq 4 -and
        @($nonfiniteRaw.observed.malformed_lines).Count -eq 0 -and
        @($nonfiniteRaw.inference.unavailable_for_inference_lines).Count -eq 0 -and
        @($nonfiniteRaw.validation.nonfinite_noncausal_lines).Count -eq 1 -and
        @($nonfiniteRaw.validation.nonfinite_noncausal_lines)[0] -eq 2 -and
        $null -eq $nonfiniteFightRecord.values.consumer_wetness -and
        $null -eq $nonfiniteFightRecord.values.copied_sweat -and
        $nonfiniteFightRecord.raw_noncausal.consumer_wetness -ceq 'NaN' -and
        $nonfiniteFightRecord.raw_noncausal.copied_sweat -ceq 'Infinity' -and
        $nonfiniteFightRecord.noncausal_validity.consumer_wetness_finite -eq 0 -and
        $nonfiniteFightRecord.noncausal_validity.copied_sweat_finite -eq 0 -and
        $nonfiniteFightMaximum.wetness -eq 0.0 -and
        $nonfiniteFightMaximum.sweat -eq 0.8 -and
        @($nonfiniteRaw.inference.cross_channel_candidates.wetness_during_dry_fight_lines).Count -eq 0 -and
        $nonfiniteRaw.validation.has_anomalies -eq 0) `
        'nonfinite consumer and copied slots stay raw and do not discard causal dry-fight evidence'

    $staleCopiedText = $fixtureText.Replace(
        'copied_wetness=0.000 copied_sweat=0.000',
        'copied_wetness=9.000 copied_sweat=9.000')
    Assert-Surface ($staleCopiedText -cne $fixtureText) 'unavailable copied mutation applied'
    $staleCopied = Invoke-Case $staleCopiedText 'unavailable-copied' $temporaryRoot
    $fightMaximum = @($staleCopied.inference.eligible_channel_maxima | Where-Object { $_.line -eq 2 })[0]
    Assert-Surface (
        @($staleCopied.validation.copied_unavailable_lines).Count -eq 4 -and
        @($staleCopied.validation.unsupported_copied_causal_lines).Count -eq 0 -and
        $fightMaximum.wetness -eq 0.0 -and $fightMaximum.sweat -eq 0.8 -and
        @($staleCopied.inference.cross_channel_candidates.wetness_during_dry_fight_lines).Count -eq 0 -and
        $staleCopied.validation.has_anomalies -eq 0) `
        'unavailable copied values remain raw but cannot affect maxima or contamination'

    $unsupportedCopiedText = $fixtureText.Replace('copied_valid=0 copied_causal=0', 'copied_valid=1 copied_causal=1')
    $unsupportedCopied = Invoke-Case $unsupportedCopiedText 'unsupported-copied-causal' $temporaryRoot
    Assert-Surface (
        @($unsupportedCopied.validation.unsupported_copied_causal_lines).Count -eq 4 -and
        @($unsupportedCopied.inference.eligible_channel_maxima).Count -eq 4 -and
        $unsupportedCopied.validation.has_anomalies -eq 1) `
        'unproven copied causal claims are rejected and never enter channel maxima'

    $dryContaminationText = $fixtureText.Replace(
        'combat=1 weather=0.000 wet_surface=0 wet_surface_uid=0x00000000 water_generation=0 water_contact=0 component_wetness=0.000',
        'combat=1 weather=0.000 wet_surface=0 wet_surface_uid=0x00000000 water_generation=0 water_contact=0 component_wetness=0.400')
    Assert-Surface ($dryContaminationText -cne $fixtureText) 'dry-fight contamination mutation applied'
    $dryContamination = Invoke-Case $dryContaminationText 'dry-contamination' $temporaryRoot
    Assert-Surface (
        @($dryContamination.inference.cross_channel_candidates.wetness_during_dry_fight_lines).Count -eq 1 -and
        $dryContamination.validation.has_anomalies -eq 1) `
        'dry-fight wetness cross-channel candidate is reported'

    $rainResidualText = $fixtureText.Replace(
        'component_wetness=0.600 component_sweat=0.000',
        'component_wetness=0.600 component_sweat=0.500')
    Assert-Surface ($rainResidualText -cne $fixtureText) 'rain residual-sweat mutation applied'
    $rainResidual = Invoke-Case $rainResidualText 'rain-residual-sweat' $temporaryRoot
    Assert-Surface (
        @($rainResidual.inference.cross_channel_candidates.sweat_without_combat_rain_or_swim_lines).Count -eq 1 -and
        @($rainResidual.inference.cross_channel_candidates.sweat_without_combat_rain_or_swim_lines)[0] -eq 3 -and
        $rainResidual.inference.cross_channel_semantics.sweat_without_combat_rain_or_swim_lines -eq
            'observation_only_noncausal' -and
        $rainResidual.validation.has_anomalies -eq 0) `
        'rain sweat is retained as a noncausal observation without contamination inference'

    $postInputSweatText = ($fixtureLines | Where-Object { $_ -match 'combat=1' }) -join "`n"
    $postInputSweatText = $postInputSweatText.Replace(
        'combat_valid=1 combat=1',
        'combat_valid=1 combat=0')
    Assert-Surface ($postInputSweatText -match 'combat=0') 'post-input sweat mutation applied'
    $postInputSweat = Invoke-Case $postInputSweatText 'post-input-sweat' $temporaryRoot
    $postInputMaximum = @($postInputSweat.inference.eligible_channel_maxima)[0]
    Assert-Surface (
        $postInputSweat.observed.record_count -eq 1 -and
        @($postInputSweat.inference.scenario_lines.unclassified).Count -eq 1 -and
        $postInputMaximum.sweat -eq 0.8 -and
        @($postInputSweat.inference.cross_channel_candidates.sweat_without_combat_rain_or_swim_lines).Count -eq 0 -and
        $postInputSweat.validation.has_anomalies -eq 0) `
        'sweat persisting after combat and velocity inputs is observed without causal inference'

    $swimOnly = ($fixtureText -split "`r?`n" | Where-Object { $_ -match 'water_contact=1' }) -join "`n"
    $swim = Invoke-Case $swimOnly 'swim-only' $temporaryRoot
    Assert-Surface (
        $swim.observed.record_count -eq 1 -and
        @($swim.inference.scenario_lines.swim).Count -eq 1 -and
        $swim.validation.has_anomalies -eq 0) `
        'standalone swim capture is classified without contamination'

    $swimExertionText = $swimOnly.Replace(
        'component_wetness=1.000 component_sweat=0.000 staged_wetness=1.000 staged_sweat=0.000 consumer_wetness=1.000 consumer_sweat=0.000',
        'component_wetness=1.000 component_sweat=0.650 staged_wetness=1.000 staged_sweat=0.650 consumer_wetness=1.000 consumer_sweat=0.900')
    Assert-Surface ($swimExertionText -cne $swimOnly) 'swim exertion-sweat mutation applied'
    $swimExertion = Invoke-Case $swimExertionText 'swim-exertion-sweat' $temporaryRoot
    $swimExertionMaximum = @($swimExertion.inference.eligible_channel_maxima)[0]
    Assert-Surface (
        $swimExertion.observed.record_count -eq 1 -and
        @($swimExertion.inference.scenario_lines.swim).Count -eq 1 -and
        $swimExertionMaximum.sweat -eq 0.65 -and
        @($swimExertion.inference.cross_channel_candidates.sweat_without_combat_rain_or_swim_lines).Count -eq 1 -and
        @($swimExertion.inference.cross_channel_candidates.sweat_without_combat_rain_or_swim_lines)[0] -eq 1 -and
        $swimExertion.inference.cross_channel_semantics.sweat_without_combat_rain_or_swim_lines -eq
            'observation_only_noncausal' -and
        $swimExertion.validation.has_anomalies -eq 0) `
        'swimming speed and exertion sweat remain expected noncausal observations'

    $duplicateSwim = Invoke-Case "$swimOnly`n$swimOnly" 'duplicate-swim-generation' $temporaryRoot
    Assert-Surface (
        $duplicateSwim.observed.record_count -eq 2 -and
        @($duplicateSwim.inference.scenario_lines.swim).Count -eq 1 -and
        @($duplicateSwim.validation.invalid_water_event_lines).Count -eq 1 -and
        @($duplicateSwim.validation.invalid_water_event_lines)[0] -eq 2 -and
        $duplicateSwim.validation.has_anomalies -eq 1) `
        'water contact is bounded to one record per collision generation'
} finally {
    if (Test-Path -LiteralPath $temporaryRoot -PathType Container) {
        [IO.Directory]::Delete($temporaryRoot, $true)
    }
}

Write-Output 'CHARACTER_SURFACE_TRACE_ANALYZER=PASS schema=1 causal=component_staged sweat=observation_only vehicle_gate=validated raw_noncausal=preserved water=event_bounded'
