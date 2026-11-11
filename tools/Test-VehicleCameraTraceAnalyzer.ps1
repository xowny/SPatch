[CmdletBinding()]
param()

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$repoRoot = [IO.Path]::GetFullPath((Split-Path -Parent $PSScriptRoot))
$analyzer = Join-Path $PSScriptRoot 'Analyze-VehicleCameraTrace.ps1'
$fixture = Join-Path $repoRoot 'tests\fixtures\vehicle-camera-trace.log'
foreach ($path in @($analyzer, $fixture)) {
    if (-not (Test-Path -LiteralPath $path -PathType Leaf)) {
        throw "Vehicle-camera analyzer test input is missing: $path"
    }
}

function Assert-Trace([bool] $Condition, [string] $Message) {
    if (-not $Condition) {
        throw "Vehicle-camera trace analyzer test failed: $Message"
    }
}

function Invoke-MutatedTraceAnalyzer(
    [string] $FixtureText,
    [string] $CaseName,
    [string] $TemporaryRoot,
    [string] $Analyzer) {
    $fixturePath = Join-Path $TemporaryRoot "$CaseName-trace.log"
    $reportPath = Join-Path $TemporaryRoot "$CaseName-report.json"
    [IO.File]::WriteAllText(
        $fixturePath,
        $FixtureText,
        [Text.UTF8Encoding]::new($false))
    & $Analyzer -LogPath $fixturePath -OutputPath $reportPath | Out-Null
    return [IO.File]::ReadAllText($reportPath) | ConvertFrom-Json
}

function Assert-InstallContractRejection(
    [object] $Report,
    [string[]] $ExpectedMismatchFields,
    [string] $Message) {
    $install = $Report.sessions[0].speed_shake_install
    $validation = $install.validation
    $actualMismatchFields = @($validation.contract_mismatch_fields)
    $missingExpectedFields = @($ExpectedMismatchFields | Where-Object {
            $actualMismatchFields -notcontains $_
        })
    $unexpectedMismatchFields = @($actualMismatchFields | Where-Object {
            $ExpectedMismatchFields -notcontains $_
        })
    Assert-Trace (
        $Report.schema_version -eq 2 -and
        $install.required -eq 1 -and
        $install.present -eq 1 -and
        $install.record_count -eq 1 -and
        $install.valid -eq 0 -and
        $install.core_hooks_complete -eq 1 -and
        $validation.has_anomalies -eq 1 -and
        $missingExpectedFields.Count -eq 0 -and
        $unexpectedMismatchFields.Count -eq 0 -and
        @($validation.missing_fields).Count -eq 0 -and
        @($validation.malformed_fields).Count -eq 0 -and
        @($validation.out_of_range_fields).Count -eq 0 -and
        $validation.thresholds_out_of_order_lines -is [System.Array] -and
        @($validation.thresholds_out_of_order_lines).Count -eq 0 -and
        $validation.stock_thresholds_out_of_order_lines -is [System.Array] -and
        @($validation.stock_thresholds_out_of_order_lines).Count -eq 0 -and
        $validation.record_after_telemetry_lines -is [System.Array] -and
        @($validation.record_after_telemetry_lines).Count -eq 0 -and
        $validation.stock_exact_mismatch_lines -is [System.Array] -and
        @($validation.stock_exact_mismatch_lines).Count -eq 0 -and
        $validation.unexpected_request_value_lines -is [System.Array] -and
        @($validation.unexpected_request_value_lines).Count -eq 0 -and
        $validation.core_hooks_incomplete_lines -is [System.Array] -and
        @($validation.core_hooks_incomplete_lines).Count -eq 0) `
        $Message
}

$temporaryRoot = Join-Path ([IO.Path]::GetTempPath()) (
    'SPatch-VehicleCameraTraceAnalyzer-' + [Guid]::NewGuid().ToString('N'))
[void] [IO.Directory]::CreateDirectory($temporaryRoot)
try {
    $outputPath = Join-Path $temporaryRoot 'report.json'
    & $analyzer -LogPath $fixture -OutputPath $outputPath
    $report = [IO.File]::ReadAllText($outputPath) | ConvertFrom-Json

    Assert-Trace ($report.schema_version -eq 2) 'schema version'
    Assert-Trace (@($report.sessions).Count -eq 3) 'session count'

    $current = $report.sessions[0]
    Assert-Trace (
        $current.camera_hook_status.parameter_setter_installed -eq 1 -and
        $current.camera_hook_status.update_installed -eq 1 -and
        $current.camera_hook_status.desired_pose_installed -eq 1 -and
        $current.camera_hook_status.angular_approach_installed -eq 1 -and
        $current.camera_hook_status.angular_approach_required -eq 1 -and
        $current.camera_hook_status.required_dynamics_hooks_complete -eq 1 -and
        $current.camera_hook_status.dynamics_mutation -eq 1) `
        'required camera-hook status'
    $currentSpeedInstall = $current.speed_shake_install
    Assert-Trace (
        $currentSpeedInstall.required -eq 1 -and
        $currentSpeedInstall.present -eq 1 -and
        $currentSpeedInstall.record_count -eq 1 -and
        $currentSpeedInstall.valid -eq 1 -and
        $currentSpeedInstall.core_hooks_complete -eq 1 -and
        $currentSpeedInstall.validation.has_anomalies -eq 0 -and
        $current.camera_hook_status.speed_shake_install_core_hooks_complete -eq 1) `
        'dedicated speed-shake installation record'
    Assert-Trace (
        $currentSpeedInstall.strength_percent -eq 125 -and
        [Math]::Abs($currentSpeedInstall.strength_scale - 1.25) -lt
            0.000001 -and
        $currentSpeedInstall.speed_curve.type -eq 'cosine_slow_in_out' -and
        $currentSpeedInstall.speed_curve.valid -eq 1 -and
        [Math]::Abs(
            $currentSpeedInstall.speed_curve.minimum_forward_mps - 20.0) -lt
            0.000001 -and
        [Math]::Abs(
            $currentSpeedInstall.speed_curve.maximum_forward_mps - 40.0) -lt
            0.000001 -and
        $currentSpeedInstall.stock_profile.reported_exact -eq 0 -and
        $currentSpeedInstall.stock_profile.expected_exact -eq 0) `
        'configured strength, curve, and stock-exact metadata'
    Assert-Trace ($current.state_probe_capture.count -eq 3) `
        'state-probe count'
    Assert-Trace (
        @($current.state_probe_capture.base_drive_branch_readable).Count -eq 2 -and
        $current.state_probe_capture.base_drive_branch_readable -contains '0' -and
        $current.state_probe_capture.base_drive_branch_readable -contains '1') `
        'Drive-branch readability summary'
    Assert-Trace (
        @($current.state_probe_capture.base_drive_branch_selected).Count -eq 2) `
        'Drive-branch selection summary'
    Assert-Trace (
        @($current.state_probe_capture.active_fields_readable).Count -eq 2 -and
        $current.state_probe_capture.active_fields_readable -contains '0' -and
        $current.state_probe_capture.active_fields_readable -contains '1' -and
        @($current.state_probe_capture.source_weight_valid).Count -eq 2 -and
        $current.state_probe_capture.source_weight_valid -contains '0' -and
        $current.state_probe_capture.source_weight_valid -contains '1' -and
        @($current.state_probe_capture.inactive_state_sanitization_failures).Count -eq 0) `
        'inactive camera-state sanitization summary'
    Assert-Trace (
        @($current.dynamic_capture.state_transitions).Count -eq 6 -and
        $current.dynamic_capture.state_transitions[0].base_drive_branch_readable -eq 1 -and
        $current.dynamic_capture.state_transitions[0].base_drive_branch_selected -eq 1 -and
        $current.dynamic_capture.state_transitions[1].base_drive_branch_selected -eq 0 -and
        $current.dynamic_capture.state_transitions[3].target_profile -eq 'road_flee' -and
        $current.dynamic_capture.state_transitions[4].target_profile -eq 'motorcycle_drive_block' -and
        $current.dynamic_capture.state_transitions[5].target_profile -eq 'motorcycle_flee') `
        'Drive-branch transitions'
    Assert-Trace (
        $current.dynamic_capture.active_counts.setter_called -eq 0 -and
        $current.dynamic_capture.active_counts.lateral_parameter_mutation -eq 6 -and
        $current.dynamic_capture.active_counts.dynamics_mutation -eq 5 -and
        $current.dynamic_capture.active_counts.desired_pose_mutation -eq 5) `
        'mutation counts'
    Assert-Trace (
        [Math]::Abs(
            $current.dynamic_capture.ranges.manual_pitch_offset.maximum -
            0.125) -lt 0.000001 -and
        [Math]::Abs(
            $current.dynamic_capture.ranges.stock_pose_pitch.maximum) -lt
            0.000001 -and
        [Math]::Abs(
            $current.dynamic_capture.ranges.pose_pitch.maximum - 0.125) -lt
            0.000001) `
        'stock and effective pitch ranges'
    Assert-Trace (
        @($current.dynamic_capture.missing_desired_pose_samples).Count -eq 1 -and
        $current.dynamic_capture.missing_desired_pose_samples[0] -eq 2) `
        'missing desired-pose sample tracking'
    Assert-Trace (
        @($current.dynamic_capture.supported_profile_pose_decision_gap_samples).Count -eq 0) `
        'supported profiles keep an evaluated decision when pose runs'

    $speedShake = $current.dynamic_capture.speed_shake
    Assert-Trace (
        $speedShake.present -eq 1 -and
        $speedShake.update_record_count -eq 7 -and
        $speedShake.desired_pose_record_count -eq 6 -and
        $speedShake.counts.enabled -eq 6 -and
        $speedShake.counts.eligible -eq 5 -and
        $speedShake.counts.state_advanced -eq 5 -and
        $speedShake.counts.pose_applied_updates -eq 4 -and
        $speedShake.counts.pose_applied_desired_poses -eq 4) `
        'speed-shake disabled, eligible, advancement, and pose counts'
    Assert-Trace (
        [Math]::Abs($speedShake.ranges.updates.signed_forward_mps.minimum + 5.0) -lt
            0.000001 -and
        [Math]::Abs($speedShake.ranges.updates.signed_forward_mps.maximum - 45.0) -lt
            0.000001 -and
        [Math]::Abs($speedShake.ranges.updates.target_factor.minimum) -lt
            0.000001 -and
        [Math]::Abs($speedShake.ranges.updates.target_factor.maximum - 1.0) -lt
            0.000001 -and
        [Math]::Abs($speedShake.ranges.updates.factor.maximum - 0.505590) -lt
            0.000001 -and
        [Math]::Abs($speedShake.ranges.updates.envelope.maximum - 0.225) -lt
            0.000001) `
        'speed-shake speed, target, factor, and envelope ranges'
    Assert-Trace (
        [Math]::Abs(
            $speedShake.ranges.desired_poses.factor.maximum - 0.505590) -lt
            0.000001 -and
        [Math]::Abs(
            $speedShake.ranges.desired_poses.envelope.maximum - 0.225) -lt
            0.000001 -and
        [Math]::Abs(
            $speedShake.maximum_absolute_channels.desired_poses.offset_right_m -
            0.015) -lt 0.000001 -and
        [Math]::Abs(
            $speedShake.maximum_absolute_channels.desired_poses.offset_up_m -
            0.030) -lt 0.000001 -and
        [Math]::Abs(
            $speedShake.maximum_absolute_channels.desired_poses.pitch_rad -
            0.002) -lt 0.000001 -and
        [Math]::Abs(
            $speedShake.maximum_absolute_channels.desired_poses.roll_rad -
            0.000750) -lt 0.000001) `
        'desired-pose speed-shake ranges and maximum absolute channels'
    Assert-Trace (
        [Math]::Abs($speedShake.channel_limits.offset_right_m - 0.039375) -lt
            0.0000001 -and
        [Math]::Abs($speedShake.channel_limits.offset_up_m - 0.109688) -lt
            0.0000001 -and
        [Math]::Abs($speedShake.channel_limits.pitch_rad - 0.005625) -lt
            0.0000001 -and
        [Math]::Abs($speedShake.channel_limits.roll_rad - 0.001873) -lt
            0.0000001) `
        'configured channel bounds from the dedicated installation record'
    Assert-Trace (
        $speedShake.collide_argument.reported_count -eq 6 -and
        $speedShake.collide_argument.true_count -eq 5 -and
        $speedShake.collide_argument.false_count -eq 1 -and
        @($speedShake.collide_argument.observed_values).Count -eq 2 -and
        $speedShake.collide_argument.observed_values -contains 0 -and
        $speedShake.collide_argument.observed_values -contains 1 -and
        $speedShake.collide_argument.pass_through_evidence -eq
            'input_argument_only' -and
        @($speedShake.collide_argument.missing_or_invalid_lines).Count -eq 0) `
        'collide argument reporting without an unsupported pass-through claim'
    Assert-Trace (
        $speedShake.anomalies.has_anomalies -eq 0 -and
        $speedShake.anomalies.unique_line_count -eq 0 -and
        @($speedShake.anomalies.target_curve_mismatch_lines).Count -eq 0 -and
        @($speedShake.anomalies.reverse_or_nonpositive_target_nonzero_lines).Count -eq 0 -and
        @($speedShake.anomalies.pose_when_ineligible_lines).Count -eq 0 -and
        @($speedShake.anomalies.channel_bound_exceeded_lines).Count -eq 0 -and
        @($speedShake.anomalies.multiple_state_advancement_samples).Count -eq 0 -and
        @($speedShake.anomalies.desired_pose_update_mismatch_lines).Count -eq 0) `
        'valid speed-shake samples have no diagnostics anomalies'
    Assert-Trace (
        $current.dynamic_capture.target_profiles -contains 'road_flee' -and
        $current.dynamic_capture.target_profiles -contains
            'motorcycle_drive_block' -and
        $current.dynamic_capture.target_profiles -contains 'motorcycle_flee' -and
        $current.dynamic_capture.vehicle_classes -contains 'motorcycle') `
        'police Flee and motorcycle fixture coverage'

    $fixtureText = [IO.File]::ReadAllText($fixture)

    $wrongChannelBoundText = $fixtureText.Replace(
        'max_offset_up_m=0.109688',
        'max_offset_up_m=0.119688')
    Assert-Trace ($wrongChannelBoundText -cne $fixtureText) `
        'wrong strength-scaled channel-bound fixture mutation'
    $wrongChannelBoundReport = Invoke-MutatedTraceAnalyzer `
        $wrongChannelBoundText 'wrong-channel-bound' $temporaryRoot $analyzer
    Assert-InstallContractRejection `
        $wrongChannelBoundReport @('max_offset_up_m') `
        'schema-v2 install rejects a wrong strength-scaled channel bound'

    $wrongStockContractText = $fixtureText.Replace(
        'stock_minimum_forward_mps=25.000 stock_maximum_forward_mps=45.000 stock_exact=0 spring_constant=10.000',
        'stock_minimum_forward_mps=24.000 stock_maximum_forward_mps=45.000 stock_exact=0 spring_constant=9.000')
    Assert-Trace ($wrongStockContractText -cne $fixtureText) `
        'wrong stock response and threshold fixture mutation'
    $wrongStockContractReport = Invoke-MutatedTraceAnalyzer `
        $wrongStockContractText 'wrong-stock-contract' $temporaryRoot $analyzer
    Assert-InstallContractRejection `
        $wrongStockContractReport `
        @('spring_constant', 'stock_minimum_forward_mps') `
        'schema-v2 install rejects wrong stock response and threshold values'

    $wrongSemanticContractText = $fixtureText.Replace(
        'maximum_forward_mps=40.000 curve=cosine_slow_in_out',
        'maximum_forward_mps=40.000 curve=linear')
    $wrongSemanticContractText = $wrongSemanticContractText.Replace(
        'max_roll_rad=0.001873 placement=pre_native_collision native_impact_state=untouched',
        'max_roll_rad=0.001873 placement=post_native_collision native_impact_state=modified')
    Assert-Trace ($wrongSemanticContractText -cne $fixtureText) `
        'wrong curve, placement, and native-impact fixture mutation'
    $wrongSemanticContractReport = Invoke-MutatedTraceAnalyzer `
        $wrongSemanticContractText 'wrong-semantic-contract' `
        $temporaryRoot $analyzer
    Assert-InstallContractRejection `
        $wrongSemanticContractReport `
        @('curve', 'native_impact_state', 'placement') `
        'schema-v2 install rejects wrong curve, placement, and native impact'

    $wrongAngularContractText = $fixtureText.Replace(
        'transaction_angular_approach_required=1 transaction_angular_approach_installed=1',
        'transaction_angular_approach_required=1 transaction_angular_approach_installed=0')
    Assert-Trace ($wrongAngularContractText -cne $fixtureText) `
        'angular required/install mismatch fixture mutation'
    $wrongAngularContractReport = Invoke-MutatedTraceAnalyzer `
        $wrongAngularContractText 'wrong-angular-contract' `
        $temporaryRoot $analyzer
    Assert-InstallContractRejection `
        $wrongAngularContractReport `
        @('transaction_angular_approach_installed') `
        'schema-v2 install rejects angular required/install mismatch'

    # Current Hooks.cpp reports the outer scope as depth=1. Keep the fixture's
    # depth=0 outer records as a backward-compatibility case, then explicitly
    # replay them with the current one-based depth convention so a valid outer
    # state advance can never be misreported as nested.
    $currentDepthFixturePath = Join-Path $temporaryRoot 'current-depth-trace.log'
    $currentDepthReportPath = Join-Path $temporaryRoot 'current-depth-report.json'
    $currentDepthFixtureText = $fixtureText.Replace('depth=0', 'depth=1')
    [IO.File]::WriteAllText(
        $currentDepthFixturePath,
        $currentDepthFixtureText,
        [Text.UTF8Encoding]::new($false))
    & $analyzer -LogPath $currentDepthFixturePath `
        -OutputPath $currentDepthReportPath
    $currentDepthReport =
        [IO.File]::ReadAllText($currentDepthReportPath) | ConvertFrom-Json
    Assert-Trace (
        @($currentDepthReport.sessions[0].dynamic_capture.speed_shake.anomalies.nested_state_advancement_lines).Count -eq 0 -and
        @($currentDepthReport.sessions[2].dynamic_capture.speed_shake.anomalies.nested_state_advancement_lines).Count -eq 1) `
        'one-based outer depth is not nested while depth greater than one is'

    $missingSetterFixturePath = Join-Path $temporaryRoot 'missing-setter-trace.log'
    $missingSetterReportPath = Join-Path $temporaryRoot 'missing-setter-report.json'
    $missingSetterFixtureText = $fixtureText.Replace(
        'speed_shake_requested=1 installed=1 setter_installed=1',
        'speed_shake_requested=1 installed=1 setter_installed=0')
    Assert-Trace ($missingSetterFixtureText -cne $fixtureText) `
        'missing-setter fixture mutation'
    [IO.File]::WriteAllText(
        $missingSetterFixturePath,
        $missingSetterFixtureText,
        [Text.UTF8Encoding]::new($false))
    & $analyzer -LogPath $missingSetterFixturePath `
        -OutputPath $missingSetterReportPath
    $missingSetterReport =
        [IO.File]::ReadAllText($missingSetterReportPath) | ConvertFrom-Json
    Assert-Trace (
        $missingSetterReport.sessions[2].camera_hook_status.parameter_setter_installed -eq 0 -and
        $missingSetterReport.sessions[2].camera_hook_status.required_dynamics_hooks_complete -eq 0) `
        'speed-shake core is incomplete without the selector setter hook'

    $poisonedFixturePath = Join-Path $temporaryRoot 'poisoned-trace.log'
    $poisonedReportPath = Join-Path $temporaryRoot 'poisoned-report.json'
    $poisonedFixtureText = $fixtureText.Replace(
        'active_fields_readable=0 source_weight_valid=0',
        'active_fields_readable=0 source_weight_valid=1')
    Assert-Trace ($poisonedFixtureText -cne $fixtureText) `
        'poisoned fixture mutation'
    [IO.File]::WriteAllText(
        $poisonedFixturePath,
        $poisonedFixtureText,
        [Text.UTF8Encoding]::new($false))
    & $analyzer -LogPath $poisonedFixturePath -OutputPath $poisonedReportPath
    $poisonedReport =
        [IO.File]::ReadAllText($poisonedReportPath) | ConvertFrom-Json
    $poisonedCapture = $poisonedReport.sessions[0].state_probe_capture
    $poisonedSanitizationFailures = @(
        $poisonedCapture.inactive_state_sanitization_failures)
    Assert-Trace (
        $poisonedSanitizationFailures.Count -eq 1) `
        'correlated inactive source-weight validity failure'

    $legacy = $report.sessions[1]
    Assert-Trace (
        $legacy.camera_hook_status.update_installed -eq 1 -and
        $legacy.camera_hook_status.desired_pose_installed -eq 1 -and
        $null -eq $legacy.camera_hook_status.angular_approach_installed -and
        $legacy.camera_hook_status.angular_approach_required -eq 1 -and
        $null -eq $legacy.camera_hook_status.required_dynamics_hooks_complete) `
        'legacy probe-field compatibility'

    $legacySpeedShake = $legacy.dynamic_capture.speed_shake
    Assert-Trace (
        $legacy.dynamic_capture.update_count -eq 1 -and
        $legacy.dynamic_capture.desired_pose_count -eq 1 -and
        $legacySpeedShake.present -eq 0 -and
        $legacySpeedShake.update_record_count -eq 0 -and
        $legacySpeedShake.desired_pose_record_count -eq 0 -and
        $legacySpeedShake.counts.enabled -eq 0 -and
        $null -eq $legacySpeedShake.ranges.updates.factor -and
        $legacySpeedShake.collide_argument.reported_count -eq 1 -and
        $legacySpeedShake.collide_argument.true_count -eq 1 -and
        $legacySpeedShake.anomalies.has_anomalies -eq 0) `
        'logs without speed-shake fields remain backward compatible'

    $invalid = $report.sessions[2]
    Assert-Trace (
        $invalid.camera_hook_status.speed_shake_requested -eq 1 -and
        $invalid.camera_hook_status.speed_shake_mutation -eq 1 -and
        $invalid.camera_hook_status.angular_approach_required -eq 0 -and
        $invalid.camera_hook_status.angular_approach_installed -eq 0 -and
        $invalid.camera_hook_status.required_dynamics_hooks_complete -eq 1) `
        'speed-shake-only hook requirements do not require angular approach'
    $invalidSpeedShake = $invalid.dynamic_capture.speed_shake
    $invalidAnomalies = $invalidSpeedShake.anomalies
    Assert-Trace (
        $invalidSpeedShake.present -eq 1 -and
        $invalidSpeedShake.update_record_count -eq 3 -and
        $invalidSpeedShake.desired_pose_record_count -eq 1 -and
        $invalidAnomalies.has_anomalies -eq 1 -and
        $invalidAnomalies.unique_line_count -eq 4) `
        'synthetic invalid speed-shake session summary'
    Assert-Trace (
        @($invalidAnomalies.update_non_finite_lines).Count -eq 1 -and
        @($invalidAnomalies.factor_out_of_bounds_lines).Count -eq 1 -and
        @($invalidAnomalies.envelope_out_of_bounds_lines).Count -eq 1 -and
        @($invalidAnomalies.target_curve_mismatch_lines).Count -eq 2 -and
        @($invalidAnomalies.reverse_or_nonpositive_target_nonzero_lines).Count -eq 1 -and
        @($invalidAnomalies.pose_when_ineligible_lines).Count -eq 2 -and
        @($invalidAnomalies.state_advanced_when_inactive_lines).Count -eq 1 -and
        @($invalidAnomalies.channel_bound_exceeded_lines).Count -eq 1) `
        'finite, bounds, exact target curve, reverse, and eligibility anomalies'
    Assert-Trace (
        @($invalidAnomalies.nested_state_advancement_lines).Count -eq 1 -and
        @($invalidAnomalies.multiple_state_advancement_samples).Count -eq 1 -and
        $invalidAnomalies.multiple_state_advancement_samples[0] -eq 1 -and
        @($invalidAnomalies.multiple_state_advancement_lines).Count -eq 2 -and
        @($invalidAnomalies.desired_pose_update_mismatch_lines).Count -eq 1 -and
        @($invalidAnomalies.collide_missing_or_invalid_lines).Count -eq 1) `
        'single-advance, desired-pose correlation, and collide anomalies'
    Assert-Trace (
        [Math]::Abs(
            $invalidSpeedShake.maximum_absolute_channels.updates.offset_right_m -
            0.040) -lt 0.000001 -and
        [Math]::Abs(
            $invalidSpeedShake.maximum_absolute_channels.updates.offset_up_m -
            0.090) -lt 0.000001 -and
        [Math]::Abs(
            $invalidSpeedShake.maximum_absolute_channels.updates.roll_rad -
            0.002) -lt 0.000001 -and
        $invalidSpeedShake.collide_argument.reported_count -eq 0 -and
        @($invalidSpeedShake.collide_argument.missing_or_invalid_lines).Count -eq 1) `
        'invalid maximum-channel and collide reporting'
} finally {
    if (Test-Path -LiteralPath $temporaryRoot -PathType Container) {
        [IO.Directory]::Delete($temporaryRoot, $true)
    }
}

Write-Output 'VEHICLE_CAMERA_TRACE_ANALYZER=PASS sessions=3 schema=2 speed_shake=validated'
