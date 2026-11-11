[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [ValidateNotNullOrEmpty()]
    [string] $LogPath,

    [string] $OutputPath = ''
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$invariant = [Globalization.CultureInfo]::InvariantCulture
$floatStyles = [Globalization.NumberStyles]::Float

function Read-Fields([string] $Message) {
    $fields = [ordered] @{}
    foreach ($match in [Regex]::Matches(
        $Message,
        '(?<key>[A-Za-z][A-Za-z0-9_]*)=(?<value>"[^"]*"|\S+)')) {
        $value = $match.Groups['value'].Value
        if ($value.Length -ge 2 -and $value[0] -eq '"' -and
            $value[$value.Length - 1] -eq '"') {
            $value = $value.Substring(1, $value.Length - 2)
        }
        $fields[$match.Groups['key'].Value] = $value
    }
    return $fields
}

function Read-Double([object] $Value) {
    if ($null -eq $Value) {
        return $null
    }
    $parsed = 0.0
    if (-not [double]::TryParse(
        [string] $Value,
        $floatStyles,
        $invariant,
        [ref] $parsed)) {
        return $null
    }
    return $parsed
}

function Read-Integer([object] $Value) {
    if ($null -eq $Value) {
        return $null
    }
    $parsed = 0L
    if (-not [long]::TryParse(
        [string] $Value,
        [Globalization.NumberStyles]::Integer,
        $invariant,
        [ref] $parsed)) {
        return $null
    }
    return $parsed
}

function Get-Field(
    [AllowNull()][Collections.IDictionary] $Fields,
    [string] $Name) {
    if ($null -ne $Fields -and $Fields.Contains($Name)) {
        return $Fields[$Name]
    }
    return $null
}

function Get-FirstField(
    [AllowNull()][Collections.IDictionary] $Fields,
    [string[]] $Names) {
    foreach ($name in $Names) {
        $value = Get-Field $Fields $name
        if ($null -ne $value) {
            return $value
        }
    }
    return $null
}

function Get-CameraHookStatus(
    [AllowNull()][Collections.IDictionary] $Fields,
    [AllowNull()][Collections.IDictionary] $SpeedShakeInstall) {
    $setterInstalled = Read-Integer (Get-FirstField $Fields @(
        'setter_installed',
        'installed'))
    $updateInstalled = Read-Integer (Get-FirstField $Fields @(
        'update_installed',
        'update_probe_installed'))
    $desiredPoseInstalled = Read-Integer (Get-FirstField $Fields @(
        'desired_pose_installed',
        'desired_pose_probe_installed'))
    $angularApproachInstalled = Read-Integer (
        Get-Field $Fields 'angular_approach_installed')
    $carRequested = Read-Integer (Get-Field $Fields 'car_requested')
    $bikeRequested = Read-Integer (Get-Field $Fields 'bike_requested')
    $speedShakeRequested = Read-Integer (
        Get-Field $Fields 'speed_shake_requested')
    $angularApproachRequired = if ($null -ne $carRequested -or
        $null -ne $bikeRequested) {
        [int] (($null -ne $carRequested -and $carRequested -ne 0) -or
               ($null -ne $bikeRequested -and $bikeRequested -ne 0))
    } else {
        $null
    }
    # Selector classification is populated by the parameter setter, so the
    # setter is part of the required core for both GTA-IV camera behavior and
    # independent GTA V speed shake.
    $requiredHookValues = @(
        $setterInstalled, $updateInstalled, $desiredPoseInstalled)
    if ($angularApproachRequired -eq 1) {
        $requiredHookValues += $angularApproachInstalled
    } elseif ($null -eq $angularApproachRequired) {
        # Older install records did not identify whether the angular hook was
        # optional, so retain the previous unknown result when it is absent.
        $requiredHookValues += $angularApproachInstalled
    }
    $complete = if (@($requiredHookValues | Where-Object {
                $null -eq $_ }).Count -ne 0) {
        $null
    } else {
        [int] (@($requiredHookValues | Where-Object { $_ -ne 0 }).Count -eq
            $requiredHookValues.Count)
    }
    $speedShakeCoreComplete = if ($null -eq $SpeedShakeInstall) {
        $null
    } else {
        Get-Field $SpeedShakeInstall 'core_hooks_complete'
    }
    $speedShakeRequired = Read-Integer (
        Get-Field $SpeedShakeInstall 'required')
    if ($speedShakeRequired -eq 1 -and $speedShakeCoreComplete -ne 1) {
        $complete = 0
    }
    return [ordered] @{
        parameter_setter_installed = $setterInstalled
        update_installed = $updateInstalled
        desired_pose_installed = $desiredPoseInstalled
        angular_approach_installed = $angularApproachInstalled
        angular_approach_required = $angularApproachRequired
        required_dynamics_hooks_complete = $complete
        dynamics_mutation =
            Read-Integer (Get-Field $Fields 'dynamics_mutation')
        speed_shake_requested = $speedShakeRequested
        speed_shake_mutation =
            Read-Integer (Get-Field $Fields 'speed_shake_mutation')
        speed_shake_install_core_hooks_complete = $speedShakeCoreComplete
    }
}

function Test-Finite([double] $Value) {
    return -not [double]::IsNaN($Value) -and
        -not [double]::IsInfinity($Value)
}

function Get-UniqueValues([object[]] $Records, [string] $Field) {
    return @(
        $Records |
            ForEach-Object { Get-Field $_.fields $Field } |
            Where-Object { $null -ne $_ -and [string] $_ -ne '' } |
            Sort-Object -Unique)
}

function Get-NumericRange([object[]] $Records, [string] $Field) {
    $values = @(
        $Records |
            ForEach-Object { Read-Double (Get-Field $_.fields $Field) } |
            Where-Object { $null -ne $_ -and (Test-Finite $_) })
    if ($values.Count -eq 0) {
        return $null
    }
    $measure = $values | Measure-Object -Minimum -Maximum -Average
    return [ordered] @{
        minimum = [double] $measure.Minimum
        maximum = [double] $measure.Maximum
        average = [double] $measure.Average
    }
}

function Get-VectorComponentRange(
    [object[]] $Records,
    [string] $Field,
    [int] $Index) {
    $values = [Collections.Generic.List[double]]::new()
    foreach ($record in $Records) {
        $raw = Get-Field $record.fields $Field
        if ($null -eq $raw) {
            continue
        }
        $parts = ([string] $raw).Split(',')
        if ($parts.Count -le $Index) {
            continue
        }
        $value = Read-Double $parts[$Index]
        if ($null -ne $value -and (Test-Finite $value)) {
            $values.Add($value)
        }
    }
    if ($values.Count -eq 0) {
        return $null
    }
    $measure = $values | Measure-Object -Minimum -Maximum -Average
    return [ordered] @{
        minimum = [double] $measure.Minimum
        maximum = [double] $measure.Maximum
        average = [double] $measure.Average
    }
}

function Get-TruthyCount([object[]] $Records, [string] $Field) {
    return @(
        $Records |
            Where-Object {
                $value = Read-Integer (Get-Field $_.fields $Field)
                $null -ne $value -and $value -ne 0
            }).Count
}

function Test-HasAnyField(
    [AllowNull()][Collections.IDictionary] $Fields,
    [string[]] $Names) {
    if ($null -eq $Fields) {
        return $false
    }
    foreach ($name in $Names) {
        if ($Fields.Contains($name)) {
            return $true
        }
    }
    return $false
}

function Get-AbsoluteNumericMaximum(
    [object[]] $Records,
    [string] $Field) {
    $values = @(
        $Records |
            ForEach-Object { Read-Double (Get-Field $_.fields $Field) } |
            Where-Object { $null -ne $_ -and (Test-Finite $_) } |
            ForEach-Object { [Math]::Abs([double] $_) })
    if ($values.Count -eq 0) {
        return $null
    }
    return [double] (($values | Measure-Object -Maximum).Maximum)
}

function Get-SpeedShakeExpectedTargetFactor(
    [double] $SignedForwardMps,
    [double] $MinimumForwardMps,
    [double] $MaximumForwardMps) {
    if ($SignedForwardMps -le $MinimumForwardMps) {
        return 0.0
    }
    if ($SignedForwardMps -ge $MaximumForwardMps) {
        return 1.0
    }
    $normalized = ($SignedForwardMps - $MinimumForwardMps) /
        ($MaximumForwardMps - $MinimumForwardMps)
    return 0.5 * (1.0 - [Math]::Cos([Math]::PI * $normalized))
}

function Test-NearlyEqual(
    [double] $Actual,
    [double] $Expected,
    [double] $Tolerance) {
    return [Math]::Abs($Actual - $Expected) -le $Tolerance
}

function Get-SpeedShakeCorrelationKey([object] $Record) {
    $sample = Read-Integer (Get-Field $Record.fields 'sample')
    if ($null -eq $sample) {
        return $null
    }
    return '{0}|{1}' -f $sample, (Get-Field $Record.fields 'component')
}

function Get-SpeedShakeInstallDiagnostics(
    [object[]] $Records,
    [AllowNull()][Collections.IDictionary] $CameraInstall,
    [bool] $Required,
    [AllowNull()][object] $FirstTelemetryLine) {
    $recordLines = @($Records | ForEach-Object { [int] $_.line })
    $record = if ($Records.Count -eq 1) { $Records[0] } else { $null }
    $fields = if ($null -ne $record) { $record.fields } else { $null }
    $missingFields = [Collections.Generic.List[string]]::new()
    $malformedFields = [Collections.Generic.List[string]]::new()
    $outOfRangeFields = [Collections.Generic.List[string]]::new()
    $contractMismatchFields = [Collections.Generic.List[string]]::new()
    $integerFields = @(
        'requested',
        'installed',
        'setter_installed',
        'update_installed',
        'desired_pose_installed',
        'feature_angular_approach_required',
        'transaction_angular_approach_required',
        'transaction_angular_approach_installed',
        'strength_percent',
        'stock_exact')
    $doubleFields = @(
        'minimum_forward_mps',
        'maximum_forward_mps',
        'stock_minimum_forward_mps',
        'stock_maximum_forward_mps',
        'spring_constant',
        'attack_seconds',
        'sustain_envelope',
        'max_offset_right_m',
        'max_offset_up_m',
        'max_pitch_rad',
        'max_roll_rad')
    $stringFields = @(
        'curve',
        'placement',
        'native_impact_state')
    $parsed = [ordered] @{}
    if ($null -ne $fields) {
        foreach ($name in $integerFields) {
            $raw = Get-Field $fields $name
            if ($null -eq $raw) {
                $missingFields.Add($name)
                $parsed[$name] = $null
                continue
            }
            $value = Read-Integer $raw
            if ($null -eq $value) {
                $malformedFields.Add($name)
            }
            $parsed[$name] = $value
        }
        foreach ($name in $doubleFields) {
            $raw = Get-Field $fields $name
            if ($null -eq $raw) {
                $missingFields.Add($name)
                $parsed[$name] = $null
                continue
            }
            $value = Read-Double $raw
            if ($null -eq $value -or -not (Test-Finite $value)) {
                $malformedFields.Add($name)
            }
            $parsed[$name] = $value
        }
        foreach ($name in $stringFields) {
            $value = Get-Field $fields $name
            if ($null -eq $value) {
                $missingFields.Add($name)
            }
            $parsed[$name] = $value
        }
    }

    $strengthPercent = Get-Field $parsed 'strength_percent'
    $minimumForwardMps = Get-Field $parsed 'minimum_forward_mps'
    $maximumForwardMps = Get-Field $parsed 'maximum_forward_mps'
    $stockMinimumForwardMps = Get-Field $parsed 'stock_minimum_forward_mps'
    $stockMaximumForwardMps = Get-Field $parsed 'stock_maximum_forward_mps'
    $springConstant = Get-Field $parsed 'spring_constant'
    $attackSeconds = Get-Field $parsed 'attack_seconds'
    $sustainEnvelope = Get-Field $parsed 'sustain_envelope'
    $stockExact = Get-Field $parsed 'stock_exact'
    $curveName = Get-Field $parsed 'curve'
    $placement = Get-Field $parsed 'placement'
    $nativeImpactState = Get-Field $parsed 'native_impact_state'
    $channelLimits = [ordered] @{
        offset_right_m = Get-Field $parsed 'max_offset_right_m'
        offset_up_m = Get-Field $parsed 'max_offset_up_m'
        pitch_rad = Get-Field $parsed 'max_pitch_rad'
        roll_rad = Get-Field $parsed 'max_roll_rad'
    }

    if ($null -ne $strengthPercent -and
        ($strengthPercent -lt 0 -or $strengthPercent -gt 300)) {
        $outOfRangeFields.Add('strength_percent')
    }
    foreach ($entry in @(
            @('minimum_forward_mps', $minimumForwardMps),
            @('maximum_forward_mps', $maximumForwardMps),
            @('stock_minimum_forward_mps', $stockMinimumForwardMps),
            @('stock_maximum_forward_mps', $stockMaximumForwardMps),
            @('sustain_envelope', $sustainEnvelope),
            @('max_offset_right_m', $channelLimits.offset_right_m),
            @('max_offset_up_m', $channelLimits.offset_up_m),
            @('max_pitch_rad', $channelLimits.pitch_rad),
            @('max_roll_rad', $channelLimits.roll_rad))) {
        if ($null -ne $entry[1] -and (Test-Finite $entry[1]) -and
            [double] $entry[1] -lt 0.0) {
            $outOfRangeFields.Add([string] $entry[0])
        }
    }
    foreach ($entry in @(
            @('spring_constant', $springConstant),
            @('attack_seconds', $attackSeconds))) {
        if ($null -ne $entry[1] -and (Test-Finite $entry[1]) -and
            [double] $entry[1] -le 0.0) {
            $outOfRangeFields.Add([string] $entry[0])
        }
    }
    if ($null -ne $stockExact -and $stockExact -notin @(0, 1)) {
        $outOfRangeFields.Add('stock_exact')
    }
    foreach ($name in @(
            'requested',
            'installed',
            'setter_installed',
            'update_installed',
            'desired_pose_installed',
            'transaction_angular_approach_required',
            'transaction_angular_approach_installed')) {
        $value = Get-Field $parsed $name
        if ($null -ne $value -and $value -notin @(0, 1)) {
            $outOfRangeFields.Add($name)
        }
    }
    $featureAngularRequired = Get-Field `
        $parsed 'feature_angular_approach_required'
    if ($null -ne $featureAngularRequired -and
        $featureAngularRequired -ne 0) {
        $outOfRangeFields.Add('feature_angular_approach_required')
    }
    $unexpectedRequestValue =
        $null -ne $record -and
        (Get-Field $parsed 'requested') -ne 1

    $thresholdsOutOfOrder =
        $null -ne $minimumForwardMps -and
        $null -ne $maximumForwardMps -and
        (Test-Finite $minimumForwardMps) -and
        (Test-Finite $maximumForwardMps) -and
        $minimumForwardMps -ge $maximumForwardMps
    $stockThresholdsOutOfOrder =
        $null -ne $stockMinimumForwardMps -and
        $null -ne $stockMaximumForwardMps -and
        (Test-Finite $stockMinimumForwardMps) -and
        (Test-Finite $stockMaximumForwardMps) -and
        $stockMinimumForwardMps -ge $stockMaximumForwardMps
    $recordAfterTelemetry =
        $null -ne $record -and
        $null -ne $FirstTelemetryLine -and
        [int] $record.line -ge [int] $FirstTelemetryLine

    $expectedStockExact = $null
    if ($null -ne $strengthPercent -and
        $null -ne $minimumForwardMps -and
        $null -ne $maximumForwardMps -and
        $null -ne $stockMinimumForwardMps -and
        $null -ne $stockMaximumForwardMps -and
        (Test-Finite $minimumForwardMps) -and
        (Test-Finite $maximumForwardMps) -and
        (Test-Finite $stockMinimumForwardMps) -and
        (Test-Finite $stockMaximumForwardMps)) {
        $expectedStockExact = [int] (
            $strengthPercent -eq 100 -and
            (Test-NearlyEqual $minimumForwardMps $stockMinimumForwardMps 0.000001) -and
            (Test-NearlyEqual $maximumForwardMps $stockMaximumForwardMps 0.000001))
    }
    $stockExactMismatch =
        $null -ne $stockExact -and
        $stockExact -in @(0, 1) -and
        $null -ne $expectedStockExact -and
        $stockExact -ne $expectedStockExact

    foreach ($contract in @(
            @('curve', $curveName, 'cosine_slow_in_out'),
            @('placement', $placement, 'pre_native_collision'),
            @('native_impact_state', $nativeImpactState, 'untouched'))) {
        if ($null -ne $contract[1] -and $contract[1] -cne $contract[2]) {
            $contractMismatchFields.Add([string] $contract[0])
        }
    }
    foreach ($contract in @(
            @('stock_minimum_forward_mps', $stockMinimumForwardMps, 25.0),
            @('stock_maximum_forward_mps', $stockMaximumForwardMps, 45.0),
            @('spring_constant', $springConstant, 10.0),
            @('attack_seconds', $attackSeconds, 1.0),
            @('sustain_envelope', $sustainEnvelope, 0.225))) {
        if ($null -ne $contract[1] -and
            (Test-Finite ([double]($contract[1]))) -and
            -not (Test-NearlyEqual `
                ([double]($contract[1])) `
                ([double]($contract[2])) `
                0.000001)) {
            $contractMismatchFields.Add([string] $contract[0])
        }
    }
    if ($null -ne $strengthPercent -and
        $strengthPercent -ge 0 -and $strengthPercent -le 300) {
        $strengthScale = [double] $strengthPercent / 100.0
        foreach ($contract in @(
                @('max_offset_right_m', $channelLimits.offset_right_m,
                  (0.0315 * $strengthScale)),
                @('max_offset_up_m', $channelLimits.offset_up_m,
                  (0.08775 * $strengthScale)),
                @('max_pitch_rad', $channelLimits.pitch_rad,
                  (0.0045 * $strengthScale)),
                @('max_roll_rad', $channelLimits.roll_rad,
                  (0.0014985 * $strengthScale)))) {
            if ($null -ne $contract[1] -and
                (Test-Finite ([double]($contract[1]))) -and
                -not (Test-NearlyEqual `
                    ([double]($contract[1])) `
                    ([double]($contract[2])) `
                    0.000001)) {
                $contractMismatchFields.Add([string] $contract[0])
            }
        }
    }
    $transactionAngularRequired = Get-Field `
        $parsed 'transaction_angular_approach_required'
    $transactionAngularInstalled = Get-Field `
        $parsed 'transaction_angular_approach_installed'
    if ($null -ne $transactionAngularRequired -and
        $null -ne $transactionAngularInstalled -and
        $transactionAngularRequired -in @(0, 1) -and
        $transactionAngularInstalled -in @(0, 1) -and
        $transactionAngularRequired -ne $transactionAngularInstalled) {
        $contractMismatchFields.Add(
            'transaction_angular_approach_installed')
    }

    $coreValues = @(
        (Get-Field $parsed 'requested'),
        (Get-Field $parsed 'installed'),
        (Get-Field $parsed 'setter_installed'),
        (Get-Field $parsed 'update_installed'),
        (Get-Field $parsed 'desired_pose_installed'))
    $coreHooksComplete = if ($null -eq $record) {
        if ($Required) { 0 } else { $null }
    } elseif (@($coreValues | Where-Object { $null -eq $_ }).Count -ne 0) {
        0
    } else {
        [int] (@($coreValues | Where-Object { $_ -eq 1 }).Count -eq
            $coreValues.Count)
    }
    $cameraCoreMismatch = $false
    if ($Required -and $null -ne $CameraInstall) {
        foreach ($name in @(
                'setter_installed',
                'update_installed',
                'desired_pose_installed')) {
            $cameraValue = Read-Integer (Get-Field $CameraInstall $name)
            $speedValue = Get-Field $parsed $name
            if ($cameraValue -ne 1 -or $speedValue -ne 1) {
                $cameraCoreMismatch = $true
                break
            }
        }
    }
    if ($cameraCoreMismatch) {
        $coreHooksComplete = 0
    }

    $curveValid =
        $null -ne $record -and
        $null -ne $minimumForwardMps -and
        $null -ne $maximumForwardMps -and
        (Test-Finite $minimumForwardMps) -and
        (Test-Finite $maximumForwardMps) -and
        $minimumForwardMps -ge 0.0 -and
        $minimumForwardMps -lt $maximumForwardMps
    $boundsValid =
        $null -ne $record -and
        $null -ne $channelLimits.offset_right_m -and
        (Test-Finite $channelLimits.offset_right_m) -and
        $channelLimits.offset_right_m -ge 0.0 -and
        $null -ne $channelLimits.offset_up_m -and
        (Test-Finite $channelLimits.offset_up_m) -and
        $channelLimits.offset_up_m -ge 0.0 -and
        $null -ne $channelLimits.pitch_rad -and
        (Test-Finite $channelLimits.pitch_rad) -and
        $channelLimits.pitch_rad -ge 0.0 -and
        $null -ne $channelLimits.roll_rad -and
        (Test-Finite $channelLimits.roll_rad) -and
        $channelLimits.roll_rad -ge 0.0
    $missingRecord = $Required -and $Records.Count -eq 0
    $duplicateRecords = $Records.Count -gt 1
    $hasAnomalies =
        $missingRecord -or $duplicateRecords -or
        $missingFields.Count -ne 0 -or
        $malformedFields.Count -ne 0 -or
        $outOfRangeFields.Count -ne 0 -or
        $thresholdsOutOfOrder -or $stockThresholdsOutOfOrder -or
        $recordAfterTelemetry -or $stockExactMismatch -or
        $unexpectedRequestValue -or $contractMismatchFields.Count -ne 0 -or
        ($Required -and $coreHooksComplete -ne 1)

    return [ordered] @{
        required = [int] $Required
        present = [int] ($Records.Count -ne 0)
        record_count = $Records.Count
        record_lines = $recordLines
        valid = [int] (-not $hasAnomalies -and $Records.Count -eq 1)
        strength_percent = $strengthPercent
        strength_scale = if ($null -ne $strengthPercent) {
            [double] $strengthPercent / 100.0
        } else {
            $null
        }
        speed_curve = [ordered] @{
            type = $curveName
            minimum_forward_mps = $minimumForwardMps
            maximum_forward_mps = $maximumForwardMps
            valid = [int] $curveValid
        }
        stock_profile = [ordered] @{
            minimum_forward_mps = $stockMinimumForwardMps
            maximum_forward_mps = $stockMaximumForwardMps
            reported_exact = $stockExact
            expected_exact = $expectedStockExact
        }
        response = [ordered] @{
            spring_constant = $springConstant
            attack_seconds = $attackSeconds
            sustain_envelope = $sustainEnvelope
        }
        channel_limits = $channelLimits
        channel_limits_valid = [int] $boundsValid
        core_hooks_complete = $coreHooksComplete
        validation = [ordered] @{
            has_anomalies = [int] $hasAnomalies
            missing_record = [int] $missingRecord
            duplicate_records = [int] $duplicateRecords
            missing_fields = @($missingFields | Sort-Object -Unique)
            malformed_fields = @($malformedFields | Sort-Object -Unique)
            out_of_range_fields = @($outOfRangeFields | Sort-Object -Unique)
            contract_mismatch_fields = @(
                $contractMismatchFields | Sort-Object -Unique)
            thresholds_out_of_order_lines = @($(if ($thresholdsOutOfOrder) {
                $recordLines
            }))
            stock_thresholds_out_of_order_lines = @($(if (
                $stockThresholdsOutOfOrder) { $recordLines }))
            record_after_telemetry_lines = @($(if ($recordAfterTelemetry) {
                $recordLines
            }))
            stock_exact_mismatch_lines = @($(if ($stockExactMismatch) {
                $recordLines
            }))
            unexpected_request_value_lines = @($(if ($unexpectedRequestValue) {
                $recordLines
            }))
            core_hooks_incomplete_lines = @($(if (
                $Required -and $coreHooksComplete -ne 1) {
                $recordLines
            }))
        }
    }
}

function Get-SpeedShakeDiagnostics(
    [object[]] $Updates,
    [object[]] $Poses,
    [Collections.IDictionary] $InstallDiagnostics) {
    $updateFieldNames = @(
        'speed_shake_enabled',
        'speed_shake_eligible',
        'speed_shake_state_advanced',
        'speed_shake_pose_applied',
        'speed_shake_signed_forward_mps',
        'speed_shake_target_factor',
        'speed_shake_factor',
        'speed_shake_envelope',
        'speed_shake_offset_right_m',
        'speed_shake_offset_up_m',
        'speed_shake_pitch_rad',
        'speed_shake_roll_rad')
    $updateBooleanFields = @(
        'speed_shake_enabled',
        'speed_shake_eligible',
        'speed_shake_state_advanced',
        'speed_shake_pose_applied')
    $updateNumericFields = @(
        'speed_shake_signed_forward_mps',
        'speed_shake_target_factor',
        'speed_shake_factor',
        'speed_shake_envelope',
        'speed_shake_offset_right_m',
        'speed_shake_offset_up_m',
        'speed_shake_pitch_rad',
        'speed_shake_roll_rad')
    $poseFieldNames = @(
        'speed_shake_pose_applied',
        'speed_shake_factor',
        'speed_shake_envelope',
        'speed_shake_offset_right_m',
        'speed_shake_offset_up_m',
        'speed_shake_pitch_rad',
        'speed_shake_roll_rad')
    $poseNumericFields = @(
        'speed_shake_factor',
        'speed_shake_envelope',
        'speed_shake_offset_right_m',
        'speed_shake_offset_up_m',
        'speed_shake_pitch_rad',
        'speed_shake_roll_rad')
    $channelLimits = $InstallDiagnostics.channel_limits
    $curve = $InstallDiagnostics.speed_curve
    $sustainEnvelope = $InstallDiagnostics.response.sustain_envelope
    $numericTolerance = 0.000002
    $targetTolerance = 0.00001

    $speedUpdates = @(
        $Updates | Where-Object {
            Test-HasAnyField $_.fields $updateFieldNames
        })
    $speedPoses = @(
        $Poses | Where-Object {
            Test-HasAnyField $_.fields $poseFieldNames
        })

    $updateInvalidFields = [Collections.Generic.List[int]]::new()
    $updateNonFinite = [Collections.Generic.List[int]]::new()
    $poseInvalidFields = [Collections.Generic.List[int]]::new()
    $poseNonFinite = [Collections.Generic.List[int]]::new()
    $factorOutOfBounds = [Collections.Generic.List[int]]::new()
    $envelopeOutOfBounds = [Collections.Generic.List[int]]::new()
    $targetCurveMismatch = [Collections.Generic.List[int]]::new()
    $reverseTargetNonzero = [Collections.Generic.List[int]]::new()
    $poseWhenIneligible = [Collections.Generic.List[int]]::new()
    $stateAdvancedWhenInactive = [Collections.Generic.List[int]]::new()
    $poseWithoutStateAdvance = [Collections.Generic.List[int]]::new()
    $channelBoundsExceeded = [Collections.Generic.List[int]]::new()
    $nestedStateAdvancement = [Collections.Generic.List[int]]::new()
    $desiredPoseWithoutUpdate = [Collections.Generic.List[int]]::new()
    $desiredPoseUpdateMismatch = [Collections.Generic.List[int]]::new()
    $collideMissingOrInvalid = [Collections.Generic.List[int]]::new()
    $advancedSampleCounts = @{}
    $advancedSampleLines = @{}
    $updatesByKey = @{}

    foreach ($record in $speedUpdates) {
        $fields = $record.fields
        $invalid = $false
        $nonFinite = $false
        foreach ($field in $updateBooleanFields) {
            $value = Read-Integer (Get-Field $fields $field)
            if ($null -eq $value -or $value -notin @(0, 1)) {
                $invalid = $true
            }
        }
        foreach ($field in $updateNumericFields) {
            $value = Read-Double (Get-Field $fields $field)
            if ($null -eq $value) {
                $invalid = $true
            } elseif (-not (Test-Finite $value)) {
                $nonFinite = $true
            }
        }
        if ($invalid) {
            $updateInvalidFields.Add([int] $record.line)
        }
        if ($nonFinite) {
            $updateNonFinite.Add([int] $record.line)
        }

        $enabled = Read-Integer (Get-Field $fields 'speed_shake_enabled')
        $eligible = Read-Integer (Get-Field $fields 'speed_shake_eligible')
        $stateAdvanced = Read-Integer (
            Get-Field $fields 'speed_shake_state_advanced')
        $poseApplied = Read-Integer (
            Get-Field $fields 'speed_shake_pose_applied')
        $speed = Read-Double (
            Get-Field $fields 'speed_shake_signed_forward_mps')
        $target = Read-Double (
            Get-Field $fields 'speed_shake_target_factor')
        $factor = Read-Double (Get-Field $fields 'speed_shake_factor')
        $envelope = Read-Double (Get-Field $fields 'speed_shake_envelope')
        $right = Read-Double (
            Get-Field $fields 'speed_shake_offset_right_m')
        $up = Read-Double (Get-Field $fields 'speed_shake_offset_up_m')
        $pitch = Read-Double (Get-Field $fields 'speed_shake_pitch_rad')
        $roll = Read-Double (Get-Field $fields 'speed_shake_roll_rad')

        foreach ($value in @($target, $factor)) {
            if ($null -ne $value -and (Test-Finite $value) -and
                ($value -lt -$numericTolerance -or
                 $value -gt 1.0 + $numericTolerance)) {
                $factorOutOfBounds.Add([int] $record.line)
                break
            }
        }
        if ($null -ne $sustainEnvelope -and
            (Test-Finite $sustainEnvelope) -and
            $null -ne $envelope -and (Test-Finite $envelope) -and
            ($envelope -lt -$numericTolerance -or
             $envelope -gt $sustainEnvelope + $numericTolerance)) {
            $envelopeOutOfBounds.Add([int] $record.line)
        }
        if ($eligible -eq 1 -and $stateAdvanced -eq 1 -and
            $curve.valid -eq 1 -and
            $null -ne $speed -and (Test-Finite $speed) -and
            $null -ne $target -and (Test-Finite $target)) {
            $expectedTarget = Get-SpeedShakeExpectedTargetFactor `
                $speed $curve.minimum_forward_mps $curve.maximum_forward_mps
            if (-not (Test-NearlyEqual $target $expectedTarget $targetTolerance)) {
                $targetCurveMismatch.Add([int] $record.line)
            }
            $reverse = Read-Integer (Get-Field $fields 'in_reverse')
            if (($speed -le 0.0 -or
                 ($null -ne $reverse -and $reverse -ne 0)) -and
                -not (Test-NearlyEqual $target 0.0 $targetTolerance)) {
                $reverseTargetNonzero.Add([int] $record.line)
            }
        }
        if ($eligible -eq 0 -and $poseApplied -eq 1) {
            $poseWhenIneligible.Add([int] $record.line)
        }
        if ($stateAdvanced -eq 1 -and
            ($enabled -ne 1 -or $eligible -ne 1)) {
            $stateAdvancedWhenInactive.Add([int] $record.line)
        }
        if ($poseApplied -eq 1 -and $stateAdvanced -ne 1) {
            $poseWithoutStateAdvance.Add([int] $record.line)
        }
        if ($InstallDiagnostics.channel_limits_valid -eq 1 -and
            (($null -ne $right -and (Test-Finite $right) -and
             [Math]::Abs($right) -gt
                 $channelLimits.offset_right_m + $numericTolerance) -or
            ($null -ne $up -and (Test-Finite $up) -and
             [Math]::Abs($up) -gt
                 $channelLimits.offset_up_m + $numericTolerance) -or
            ($null -ne $pitch -and (Test-Finite $pitch) -and
             [Math]::Abs($pitch) -gt
                 $channelLimits.pitch_rad + $numericTolerance) -or
            ($null -ne $roll -and (Test-Finite $roll) -and
             [Math]::Abs($roll) -gt
                 $channelLimits.roll_rad + $numericTolerance))) {
            $channelBoundsExceeded.Add([int] $record.line)
        }

        $key = Get-SpeedShakeCorrelationKey $record
        if ($null -ne $key) {
            if (-not $updatesByKey.ContainsKey($key)) {
                $updatesByKey[$key] = $record
            }
            if ($stateAdvanced -eq 1) {
                if (-not $advancedSampleCounts.ContainsKey($key)) {
                    $advancedSampleCounts[$key] = 0
                    $advancedSampleLines[$key] =
                        [Collections.Generic.List[int]]::new()
                }
                ++$advancedSampleCounts[$key]
                $advancedSampleLines[$key].Add([int] $record.line)
                $depth = Read-Integer (Get-Field $fields 'depth')
                # Hooks.cpp logs one-based scope depth: 1 is the outer Chase
                # Update and values above 1 are nested. Older records that
                # used 0 for the outer scope remain valid for compatibility.
                if ($null -ne $depth -and $depth -gt 1) {
                    $nestedStateAdvancement.Add([int] $record.line)
                }
            }
        }
    }

    $multipleAdvancementSamples = [Collections.Generic.List[long]]::new()
    $multipleAdvancementLines = [Collections.Generic.List[int]]::new()
    foreach ($key in $advancedSampleCounts.Keys) {
        if ($advancedSampleCounts[$key] -le 1) {
            continue
        }
        $sampleText = ([string] $key).Split('|')[0]
        $sample = Read-Integer $sampleText
        if ($null -ne $sample) {
            $multipleAdvancementSamples.Add($sample)
        }
        foreach ($line in $advancedSampleLines[$key]) {
            $multipleAdvancementLines.Add([int] $line)
        }
    }

    foreach ($record in $speedPoses) {
        $fields = $record.fields
        $invalid = $false
        $nonFinite = $false
        $poseApplied = Read-Integer (
            Get-Field $fields 'speed_shake_pose_applied')
        if ($null -eq $poseApplied -or $poseApplied -notin @(0, 1)) {
            $invalid = $true
        }
        foreach ($field in $poseNumericFields) {
            $value = Read-Double (Get-Field $fields $field)
            if ($null -eq $value) {
                $invalid = $true
            } elseif (-not (Test-Finite $value)) {
                $nonFinite = $true
            }
        }
        if ($invalid) {
            $poseInvalidFields.Add([int] $record.line)
        }
        if ($nonFinite) {
            $poseNonFinite.Add([int] $record.line)
        }

        $factor = Read-Double (Get-Field $fields 'speed_shake_factor')
        $envelope = Read-Double (Get-Field $fields 'speed_shake_envelope')
        $right = Read-Double (
            Get-Field $fields 'speed_shake_offset_right_m')
        $up = Read-Double (Get-Field $fields 'speed_shake_offset_up_m')
        $pitch = Read-Double (Get-Field $fields 'speed_shake_pitch_rad')
        $roll = Read-Double (Get-Field $fields 'speed_shake_roll_rad')
        if ($null -ne $factor -and (Test-Finite $factor) -and
            ($factor -lt -$numericTolerance -or
             $factor -gt 1.0 + $numericTolerance)) {
            $factorOutOfBounds.Add([int] $record.line)
        }
        if ($null -ne $sustainEnvelope -and
            (Test-Finite $sustainEnvelope) -and
            $null -ne $envelope -and (Test-Finite $envelope) -and
            ($envelope -lt -$numericTolerance -or
             $envelope -gt $sustainEnvelope + $numericTolerance)) {
            $envelopeOutOfBounds.Add([int] $record.line)
        }
        if ($InstallDiagnostics.channel_limits_valid -eq 1 -and
            (($null -ne $right -and (Test-Finite $right) -and
             [Math]::Abs($right) -gt
                 $channelLimits.offset_right_m + $numericTolerance) -or
            ($null -ne $up -and (Test-Finite $up) -and
             [Math]::Abs($up) -gt
                 $channelLimits.offset_up_m + $numericTolerance) -or
            ($null -ne $pitch -and (Test-Finite $pitch) -and
             [Math]::Abs($pitch) -gt
                 $channelLimits.pitch_rad + $numericTolerance) -or
            ($null -ne $roll -and (Test-Finite $roll) -and
             [Math]::Abs($roll) -gt
                 $channelLimits.roll_rad + $numericTolerance))) {
            $channelBoundsExceeded.Add([int] $record.line)
        }

        $key = Get-SpeedShakeCorrelationKey $record
        if ($null -eq $key -or -not $updatesByKey.ContainsKey($key)) {
            $desiredPoseWithoutUpdate.Add([int] $record.line)
            continue
        }
        $update = $updatesByKey[$key]
        $updateEligible = Read-Integer (
            Get-Field $update.fields 'speed_shake_eligible')
        if ($updateEligible -eq 0 -and $poseApplied -eq 1) {
            $poseWhenIneligible.Add([int] $record.line)
        }
        $mismatch = $false
        if ((Read-Integer (
                Get-Field $update.fields 'speed_shake_pose_applied')) -ne
            $poseApplied) {
            $mismatch = $true
        }
        foreach ($field in $poseNumericFields) {
            $updateValue = Read-Double (Get-Field $update.fields $field)
            $poseValue = Read-Double (Get-Field $fields $field)
            if ($null -eq $updateValue -or $null -eq $poseValue -or
                -not (Test-Finite $updateValue) -or
                -not (Test-Finite $poseValue) -or
                -not (Test-NearlyEqual (
                    $updateValue) $poseValue $numericTolerance)) {
                $mismatch = $true
                break
            }
        }
        if ($mismatch) {
            $desiredPoseUpdateMismatch.Add([int] $record.line)
        }
    }

    $collideValues = [Collections.Generic.List[long]]::new()
    foreach ($record in $Poses) {
        $collide = Read-Integer (Get-Field $record.fields 'collide')
        if ($null -eq $collide -or $collide -notin @(0, 1)) {
            $collideMissingOrInvalid.Add([int] $record.line)
        } else {
            $collideValues.Add($collide)
        }
    }

    $tuningAnomalyLines = if (
        $InstallDiagnostics.validation.has_anomalies -eq 1) {
        @($InstallDiagnostics.record_lines)
    } else {
        @()
    }
    $allAnomalyLines = @(
        foreach ($collection in @(
                $updateInvalidFields,
                $updateNonFinite,
                $poseInvalidFields,
                $poseNonFinite,
                $factorOutOfBounds,
                $envelopeOutOfBounds,
                $targetCurveMismatch,
                $reverseTargetNonzero,
                $poseWhenIneligible,
                $stateAdvancedWhenInactive,
                $poseWithoutStateAdvance,
                $channelBoundsExceeded,
                $nestedStateAdvancement,
                $multipleAdvancementLines,
                $desiredPoseWithoutUpdate,
                $desiredPoseUpdateMismatch,
                $collideMissingOrInvalid,
                $tuningAnomalyLines)) {
            foreach ($line in $collection) {
                [int] $line
            }
        })
    $allAnomalyLines = @($allAnomalyLines | Sort-Object -Unique)

    return [ordered] @{
        install = $InstallDiagnostics
        present = [int] ($speedUpdates.Count -ne 0 -or $speedPoses.Count -ne 0)
        update_record_count = $speedUpdates.Count
        desired_pose_record_count = $speedPoses.Count
        counts = [ordered] @{
            enabled = Get-TruthyCount $speedUpdates 'speed_shake_enabled'
            eligible = Get-TruthyCount $speedUpdates 'speed_shake_eligible'
            state_advanced =
                Get-TruthyCount $speedUpdates 'speed_shake_state_advanced'
            pose_applied_updates =
                Get-TruthyCount $speedUpdates 'speed_shake_pose_applied'
            pose_applied_desired_poses =
                Get-TruthyCount $speedPoses 'speed_shake_pose_applied'
        }
        ranges = [ordered] @{
            updates = [ordered] @{
                signed_forward_mps = Get-NumericRange `
                    $speedUpdates 'speed_shake_signed_forward_mps'
                target_factor = Get-NumericRange `
                    $speedUpdates 'speed_shake_target_factor'
                factor = Get-NumericRange $speedUpdates 'speed_shake_factor'
                envelope = Get-NumericRange `
                    $speedUpdates 'speed_shake_envelope'
                offset_right_m = Get-NumericRange `
                    $speedUpdates 'speed_shake_offset_right_m'
                offset_up_m = Get-NumericRange `
                    $speedUpdates 'speed_shake_offset_up_m'
                pitch_rad = Get-NumericRange `
                    $speedUpdates 'speed_shake_pitch_rad'
                roll_rad = Get-NumericRange `
                    $speedUpdates 'speed_shake_roll_rad'
            }
            desired_poses = [ordered] @{
                factor = Get-NumericRange $speedPoses 'speed_shake_factor'
                envelope = Get-NumericRange `
                    $speedPoses 'speed_shake_envelope'
                offset_right_m = Get-NumericRange `
                    $speedPoses 'speed_shake_offset_right_m'
                offset_up_m = Get-NumericRange `
                    $speedPoses 'speed_shake_offset_up_m'
                pitch_rad = Get-NumericRange `
                    $speedPoses 'speed_shake_pitch_rad'
                roll_rad = Get-NumericRange `
                    $speedPoses 'speed_shake_roll_rad'
            }
        }
        maximum_absolute_channels = [ordered] @{
            updates = [ordered] @{
                offset_right_m = Get-AbsoluteNumericMaximum `
                    $speedUpdates 'speed_shake_offset_right_m'
                offset_up_m = Get-AbsoluteNumericMaximum `
                    $speedUpdates 'speed_shake_offset_up_m'
                pitch_rad = Get-AbsoluteNumericMaximum `
                    $speedUpdates 'speed_shake_pitch_rad'
                roll_rad = Get-AbsoluteNumericMaximum `
                    $speedUpdates 'speed_shake_roll_rad'
            }
            desired_poses = [ordered] @{
                offset_right_m = Get-AbsoluteNumericMaximum `
                    $speedPoses 'speed_shake_offset_right_m'
                offset_up_m = Get-AbsoluteNumericMaximum `
                    $speedPoses 'speed_shake_offset_up_m'
                pitch_rad = Get-AbsoluteNumericMaximum `
                    $speedPoses 'speed_shake_pitch_rad'
                roll_rad = Get-AbsoluteNumericMaximum `
                    $speedPoses 'speed_shake_roll_rad'
            }
        }
        channel_limits = $channelLimits
        collide_argument = [ordered] @{
            reported_count = $collideValues.Count
            true_count = @($collideValues | Where-Object { $_ -eq 1 }).Count
            false_count = @($collideValues | Where-Object { $_ -eq 0 }).Count
            observed_values = @($collideValues | Sort-Object -Unique)
            missing_or_invalid_lines = @(
                $collideMissingOrInvalid | Sort-Object -Unique)
            pass_through_evidence = 'input_argument_only'
        }
        anomalies = [ordered] @{
            has_anomalies = [int] (
                $allAnomalyLines.Count -ne 0 -or
                $InstallDiagnostics.validation.has_anomalies -eq 1)
            unique_line_count = $allAnomalyLines.Count
            all_lines = $allAnomalyLines
            update_missing_or_invalid_field_lines = @(
                $updateInvalidFields | Sort-Object -Unique)
            update_non_finite_lines = @(
                $updateNonFinite | Sort-Object -Unique)
            desired_pose_missing_or_invalid_field_lines = @(
                $poseInvalidFields | Sort-Object -Unique)
            desired_pose_non_finite_lines = @(
                $poseNonFinite | Sort-Object -Unique)
            factor_out_of_bounds_lines = @(
                $factorOutOfBounds | Sort-Object -Unique)
            envelope_out_of_bounds_lines = @(
                $envelopeOutOfBounds | Sort-Object -Unique)
            target_curve_mismatch_lines = @(
                $targetCurveMismatch | Sort-Object -Unique)
            reverse_or_nonpositive_target_nonzero_lines = @(
                $reverseTargetNonzero | Sort-Object -Unique)
            pose_when_ineligible_lines = @(
                $poseWhenIneligible | Sort-Object -Unique)
            state_advanced_when_inactive_lines = @(
                $stateAdvancedWhenInactive | Sort-Object -Unique)
            pose_without_state_advancement_lines = @(
                $poseWithoutStateAdvance | Sort-Object -Unique)
            channel_bound_exceeded_lines = @(
                $channelBoundsExceeded | Sort-Object -Unique)
            nested_state_advancement_lines = @(
                $nestedStateAdvancement | Sort-Object -Unique)
            multiple_state_advancement_samples = @(
                $multipleAdvancementSamples | Sort-Object -Unique)
            multiple_state_advancement_lines = @(
                $multipleAdvancementLines | Sort-Object -Unique)
            desired_pose_without_update_lines = @(
                $desiredPoseWithoutUpdate | Sort-Object -Unique)
            desired_pose_update_mismatch_lines = @(
                $desiredPoseUpdateMismatch | Sort-Object -Unique)
            collide_missing_or_invalid_lines = @(
                $collideMissingOrInvalid | Sort-Object -Unique)
            install_validation = $InstallDiagnostics.validation
        }
    }
}

function Get-OnFootYawStickMagnitude([object] $Record) {
    $ok = Read-Integer (Get-Field $Record.fields 'xinput_ok')
    if ($ok -ne 1) {
        return $null
    }
    $rx = Read-Integer (Get-Field $Record.fields 'xinput_rx')
    $ry = Read-Integer (Get-Field $Record.fields 'xinput_ry')
    if ($null -eq $rx -or $null -eq $ry) {
        return $null
    }
    return [Math]::Max(
        [Math]::Abs([double] $rx),
        [Math]::Abs([double] $ry))
}

function Get-OnFootYawDiagnostics([object[]] $Records) {
    $hits = @($Records | Where-Object {
            (Get-Field $_.fields 'event') -eq 'hit' })
    $posts = @($Records | Where-Object {
            (Get-Field $_.fields 'event') -eq 'hit_post' })
    $mapped = @($Records | Where-Object {
            (Get-Field $_.fields 'event') -eq 'site_mapped' })
    $deflected = [Collections.Generic.List[object]]::new()
    $centered = [Collections.Generic.List[object]]::new()
    $stickSamples = [Collections.Generic.List[object]]::new()
    foreach ($record in $hits) {
        $magnitude = Get-OnFootYawStickMagnitude $record
        if ($null -eq $magnitude) {
            continue
        }
        $stickSamples.Add($record)
        # Stock XINPUT_GAMEPAD_RIGHT_THUMB_DEADZONE is 8689; anything above
        # it is a deliberate right-stick deflection.
        if ($magnitude -gt 8689) {
            $deflected.Add($record)
        } else {
            $centered.Add($record)
        }
    }
    $verdict = 'no_data'
    if ($hits.Count -ne 0) {
        if ($stickSamples.Count -eq 0) {
            $verdict = 'no_stick_reference'
        } elseif ($deflected.Count -eq 0) {
            $verdict = 'inconclusive_no_stick_deflection'
        } else {
            $centeredRate = Get-NumericRange $centered 'rate'
            $deflectedRate = Get-NumericRange $deflected 'rate'
            $centeredTarget = Get-NumericRange $centered 'target'
            $deflectedTarget = Get-NumericRange $deflected 'target'
            $same = $false
            if ($null -ne $centeredRate -and $null -ne $deflectedRate -and
                $null -ne $centeredTarget -and $null -ne $deflectedTarget) {
                $same =
                    [Math]::Abs($centeredRate.minimum - $deflectedRate.minimum) -lt 1e-6 -and
                    [Math]::Abs($centeredRate.maximum - $deflectedRate.maximum) -lt 1e-6 -and
                    [Math]::Abs($centeredTarget.minimum - $deflectedTarget.minimum) -lt 1e-6 -and
                    [Math]::Abs($centeredTarget.maximum - $deflectedTarget.maximum) -lt 1e-6
            }
            if ($same) {
                # Stick motion leaves the approach args untouched: manual
                # turning must bypass this site, so holding (return false)
                # is worth a gated trial. Confirm visually on the live build.
                $verdict = 'stick_not_visible_in_approach_args'
            } else {
                # Stick motion reaches this site through rate/target: holding
                # would freeze stick-driven yaw. Do NOT hold.
                $verdict = 'stick_visible_in_approach_args'
            }
        }
    }
    # Pair each hit_post with its hit. The probe logs hit, invokes the
    # native once, then logs hit_post, so the two are adjacent in this
    # stream: match the newest unmatched hit (same return_rva preferred;
    # the pre_current echo guards cross-pairing when rvas repeat).
    $pending = [Collections.Generic.List[object]]::new()
    $pairs = [Collections.Generic.List[object]]::new()
    $unpairedPostCount = 0
    foreach ($record in $Records) {
        $recordEvent = Get-Field $record.fields 'event'
        if ($recordEvent -eq 'hit') {
            $pending.Add($record)
        } elseif ($recordEvent -eq 'hit_post') {
            if ($pending.Count -eq 0) {
                $unpairedPostCount += 1
                continue
            }
            $postRva = [string] (Get-Field $record.fields 'return_rva')
            $matchIndex = -1
            for ($i = $pending.Count - 1; $i -ge 0; $i--) {
                if ([string] (Get-Field $pending[$i].fields 'return_rva') -eq $postRva) {
                    $matchIndex = $i
                    break
                }
            }
            if ($matchIndex -lt 0) {
                $matchIndex = $pending.Count - 1
            }
            $hitRecord = $pending[$matchIndex]
            $pending.RemoveAt($matchIndex)
            $pre = Read-Double (Get-Field $hitRecord.fields 'current')
            $post = Read-Double (Get-Field $record.fields 'post_current')
            $targetValue = Read-Double (Get-Field $hitRecord.fields 'target')
            if ($null -eq $targetValue) {
                $targetValue = Read-Double (Get-Field $record.fields 'target')
            }
            $rateValue = Read-Double (Get-Field $hitRecord.fields 'rate')
            if ($null -eq $rateValue) {
                $rateValue = Read-Double (Get-Field $record.fields 'rate')
            }
            $dtValue = Read-Double (Get-Field $hitRecord.fields 'dt')
            if ($null -eq $dtValue) {
                $dtValue = Read-Double (Get-Field $record.fields 'dt')
            }
            $postVsTarget = $null
            $gap = $null
            $rateDelta = $null
            $step = $null
            $stepVsRateDelta = $null
            if ($null -ne $pre -and $null -ne $post -and
                $null -ne $targetValue -and $null -ne $rateValue -and
                $null -ne $dtValue -and (Test-Finite $pre) -and
                (Test-Finite $post) -and (Test-Finite $targetValue) -and
                (Test-Finite $rateValue) -and (Test-Finite $dtValue)) {
                $gap = $targetValue - $pre
                $rateDelta = $rateValue * $dtValue
                $step = $post - $pre
                $postVsTarget = $post - $targetValue
                $capped = [Math]::Min([Math]::Abs($gap), $rateDelta)
                if ($gap -lt 0.0) {
                    $capped = -$capped
                }
                $stepVsRateDelta = $step - $capped
            }
            $hitMagnitude = Get-OnFootYawStickMagnitude $hitRecord
            $pairDeflected = ($null -ne $hitMagnitude) -and
                ($hitMagnitude -gt 8689)
            $pairs.Add([ordered] @{
                    hit_line = $hitRecord.line
                    post_line = $record.line
                    stick_deflected = $pairDeflected
                    fields = [ordered] @{
                        pre_current = $pre
                        post_current = $post
                        target = $targetValue
                        rate = $rateValue
                        dt = $dtValue
                        post_vs_target = $postVsTarget
                        gap = $gap
                        rate_delta = $rateDelta
                        step = $step
                        step_vs_rate_delta = $stepVsRateDelta
                    }
                })
        }
    }
    # Provisional hold rule over deflected, fully-numeric pairs:
    #   snap        := |post-target| <= 1e-5 while rate*dt < 0.5*|gap|
    #                  (one native call jumped a far target: the approach
    #                  snaps, so manual yaw must bypass this site).
    #   incremental := step ~= sign(gap)*min(|gap|, rate*dt) within
    #                  max(1e-5, 20% of that budget) (this site eases yaw
    #                  forward one capped advance per call: holding would
    #                  freeze stick-driven yaw).
    # ~all (>= 90%) of the decisive pairs snapping => HOLD-SAFE;
    # ~all advancing by the capped budget => HOLD-UNSAFE.
    $evaluable = @($pairs | Where-Object {
            $_.stick_deflected -and
            $null -ne $_.fields['post_vs_target'] -and
            $null -ne $_.fields['gap'] -and
            $null -ne $_.fields['rate_delta'] -and
            $null -ne $_.fields['step_vs_rate_delta'] })
    $snapCount = 0
    $incrementalCount = 0
    $atTargetCount = 0
    $otherCount = 0
    foreach ($pair in $evaluable) {
        $pairGap = [double] $pair.fields['gap']
        $pairPostVsTarget = [double] $pair.fields['post_vs_target']
        $pairRateDelta = [double] $pair.fields['rate_delta']
        $pairRate = [double] $pair.fields['rate']
        $pairDt = [double] $pair.fields['dt']
        $pairResidual = [double] $pair.fields['step_vs_rate_delta']
        if ($pairDt -le 0.0 -or $pairRate -lt 0.0) {
            $otherCount += 1
        } elseif ([Math]::Abs($pairGap) -le 1e-5) {
            $atTargetCount += 1
        } elseif ([Math]::Abs($pairPostVsTarget) -le 1e-5 -and
            $pairRateDelta -lt (0.5 * [Math]::Abs($pairGap))) {
            $snapCount += 1
        } else {
            $expected = [Math]::Min([Math]::Abs($pairGap), $pairRateDelta)
            $tolerance = [Math]::Max(1e-5, 0.2 * $expected)
            if ([Math]::Abs($pairResidual) -le $tolerance) {
                $incrementalCount += 1
            } else {
                $otherCount += 1
            }
        }
    }
    $decisive = $snapCount + $incrementalCount + $otherCount
    $provisional = 'no_post_data'
    if ($pairs.Count -ne 0) {
        if ($evaluable.Count -eq 0) {
            $provisional = 'inconclusive_no_deflected_pairs'
        } elseif ($decisive -eq 0) {
            $provisional = 'inconclusive_already_at_target'
        } elseif (($snapCount / $decisive) -ge 0.9) {
            $provisional = 'hold_safe_provisional'
        } elseif (($incrementalCount / $decisive) -ge 0.9) {
            $provisional = 'hold_unsafe_provisional'
        } else {
            $provisional = 'inconclusive_provisional'
        }
    }
    return [ordered] @{
        hit_count = $hits.Count
        hit_post_count = $posts.Count
        paired_count = $pairs.Count
        unpaired_hit_count = $pending.Count
        unpaired_post_count = $unpairedPostCount
        site_mapped = [int] ($mapped.Count -ne 0)
        return_rvas = @(Get-UniqueValues $hits 'return_rva')
        layouts = @(Get-UniqueValues $hits 'layout')
        in_vehicle_read_ok = @(Get-UniqueValues $hits 'in_vehicle_read_ok')
        in_vehicle = @(Get-UniqueValues $hits 'in_vehicle')
        stick_samples = $stickSamples.Count
        stick_deflected_hits = $deflected.Count
        stick_centered_hits = $centered.Count
        pairs = @($pairs)
        post_vs_target = Get-NumericRange $pairs 'post_vs_target'
        step_vs_rate_delta = Get-NumericRange $pairs 'step_vs_rate_delta'
        hold_provisional = $provisional
        provisional_detail = [ordered] @{
            evaluable_deflected_pairs = $evaluable.Count
            snap_count = $snapCount
            incremental_count = $incrementalCount
            at_target_count = $atTargetCount
            other_count = $otherCount
        }
        ranges = [ordered] @{
            current = Get-NumericRange $hits 'current'
            target = Get-NumericRange $hits 'target'
            rate = Get-NumericRange $hits 'rate'
            dt = Get-NumericRange $hits 'dt'
            xinput_rx = Get-NumericRange $hits 'xinput_rx'
            xinput_ry = Get-NumericRange $hits 'xinput_ry'
            deflected_rate = Get-NumericRange $deflected 'rate'
            deflected_target = Get-NumericRange $deflected 'target'
            centered_rate = Get-NumericRange $centered 'rate'
            centered_target = Get-NumericRange $centered 'target'
            post_current = Get-NumericRange $pairs 'post_current'
            post_vs_target = Get-NumericRange $pairs 'post_vs_target'
            step = Get-NumericRange $pairs 'step'
            step_vs_rate_delta = Get-NumericRange $pairs 'step_vs_rate_delta'
            rate_delta = Get-NumericRange $pairs 'rate_delta'
        }
        hold_verdict = $verdict
    }
}

function Get-InactiveStateSanitizationFailures([object[]] $Records) {
    $failures = [Collections.Generic.List[int]]::new()
    foreach ($record in $Records) {
        $activeFieldsReadable = Read-Integer (
            Get-Field $record.fields 'active_fields_readable')
        if ($null -eq $activeFieldsReadable -or
            $activeFieldsReadable -ne 0) {
            continue
        }
        $valid = $true
        foreach ($field in @(
                'source_weight_valid',
                'source_weight',
                'update_eye',
                'looking_back',
                'state_b5a',
                'state_b5b',
                'state_b5c')) {
            $value = Read-Double (Get-Field $record.fields $field)
            if ($null -eq $value -or -not (Test-Finite $value) -or
                $value -ne 0.0) {
                $valid = $false
                break
            }
        }
        $targetParameters = [string] (
            Get-Field $record.fields 'target_parameters')
        if ($targetParameters -notmatch '^0x0+$') {
            $valid = $false
        }
        if (-not $valid) {
            $failures.Add([int] $record.line)
        }
    }
    return @($failures)
}

function Get-StateTransitions([object[]] $Records) {
    $transitions = [Collections.Generic.List[object]]::new()
    $previous = $null
    foreach ($record in $Records) {
        $fields = $record.fields
        $state = '{0}|{1}|{2}|{3}|{4}|{5}|{6}' -f
            (Get-Field $fields 'subject'),
            (Get-Field $fields 'vehicle_class'),
            (Get-Field $fields 'target_profile'),
            (Get-Field $fields 'target_context'),
            (Get-Field $fields 'target_symbol'),
            (Get-Field $fields 'base_drive_branch_readable'),
            (Get-Field $fields 'base_drive_branch_selected')
        if ($state -eq $previous) {
            continue
        }
        $transitions.Add([ordered] @{
            timestamp = $record.timestamp
            sample = Read-Integer (Get-Field $fields 'sample')
            subject = Get-Field $fields 'subject'
            vehicle_class = Get-Field $fields 'vehicle_class'
            target_profile = Get-Field $fields 'target_profile'
            target_context = Read-Integer (Get-Field $fields 'target_context')
            target_symbol = Get-Field $fields 'target_symbol'
            base_drive_branch_readable =
                Read-Integer (Get-Field $fields 'base_drive_branch_readable')
            base_drive_branch_selected =
                Read-Integer (Get-Field $fields 'base_drive_branch_selected')
        })
        $previous = $state
    }
    return @($transitions)
}

function New-TraceSession([int] $Index, [string] $Timestamp, [object] $Identity) {
    return [ordered] @{
        index = $Index
        started_at = $Timestamp
        identity = $Identity
        hook_install = $null
        speed_shake_installs = [Collections.Generic.List[object]]::new()
        hook_commit = $null
        state_probes = [Collections.Generic.List[object]]::new()
        updates = [Collections.Generic.List[object]]::new()
        poses = [Collections.Generic.List[object]]::new()
        onfoot_hits = [Collections.Generic.List[object]]::new()
        warnings = [Collections.Generic.List[string]]::new()
        errors = [Collections.Generic.List[string]]::new()
    }
}

$resolvedLogPath = [IO.Path]::GetFullPath($LogPath)
if (-not (Test-Path -LiteralPath $resolvedLogPath -PathType Leaf)) {
    throw "Vehicle-camera trace log does not exist: $resolvedLogPath"
}

$sessions = [Collections.Generic.List[object]]::new()
$current = $null
$lineNumber = 0
foreach ($line in [IO.File]::ReadLines($resolvedLogPath)) {
    ++$lineNumber
    $parsed = [Regex]::Match(
        $line,
        '^\[(?<timestamp>[^\]]+)\] \[(?<level>[^\]]+)\] (?<message>.*)$')
    if (-not $parsed.Success) {
        continue
    }

    $timestamp = $parsed.Groups['timestamp'].Value
    $level = $parsed.Groups['level'].Value
    $message = $parsed.Groups['message'].Value
    if ($message.StartsWith('module_identity ', [StringComparison]::Ordinal)) {
        $current = New-TraceSession `
            -Index ($sessions.Count + 1) `
            -Timestamp $timestamp `
            -Identity (Read-Fields $message)
        $sessions.Add($current)
        continue
    }
    if ($null -eq $current) {
        continue
    }

    if ($level -eq 'WARN') {
        $current.warnings.Add($line)
    } elseif ($level -eq 'ERROR') {
        $current.errors.Add($line)
    }

    if ($message.StartsWith('gtaiv_vehicle_camera ', [StringComparison]::Ordinal)) {
        $current.hook_install = Read-Fields $message
        continue
    }
    if ($message.StartsWith('gtav_speed_shake ', [StringComparison]::Ordinal)) {
        $current.speed_shake_installs.Add([ordered] @{
            timestamp = $timestamp
            line = $lineNumber
            fields = Read-Fields $message
        })
        continue
    }
    if ($message.StartsWith('hook_transaction_committed ', [StringComparison]::Ordinal)) {
        $current.hook_commit = Read-Fields $message
        continue
    }
    if ($message.StartsWith(
        'gtaiv_vehicle_camera_probe event=state_change ',
        [StringComparison]::Ordinal)) {
        $current.state_probes.Add([ordered] @{
            timestamp = $timestamp
            line = $lineNumber
            fields = Read-Fields $message
        })
        continue
    }
    if ($message.StartsWith(
        'gtaiv_vehicle_camera_dynamic event=update ',
        [StringComparison]::Ordinal)) {
        $current.updates.Add([ordered] @{
            timestamp = $timestamp
            line = $lineNumber
            fields = Read-Fields $message
        })
        continue
    }
    if ($message.StartsWith(
        'gtaiv_vehicle_camera_dynamic event=desired_pose ',
        [StringComparison]::Ordinal)) {
        $current.poses.Add([ordered] @{
            timestamp = $timestamp
            line = $lineNumber
            fields = Read-Fields $message
        })
        continue
    }
    if ($message.StartsWith('onfoot_yaw_probe ', [StringComparison]::Ordinal)) {
        $current.onfoot_hits.Add([ordered] @{
            timestamp = $timestamp
            line = $lineNumber
            fields = Read-Fields $message
        })
        continue
    }
}

if ($sessions.Count -eq 0) {
    throw 'No SPatch module sessions were found in the supplied log.'
}

$sessionSummaries = [Collections.Generic.List[object]]::new()
foreach ($session in $sessions) {
    $stateProbes = @($session.state_probes)
    $updates = @($session.updates)
    $poses = @($session.poses)
    $onfootHits = @($session.onfoot_hits)
    $speedShakeInstalls = @($session.speed_shake_installs)
    $hasEnabledSpeedShakeTelemetry =
        @($updates | Where-Object {
                (Read-Integer (
                    Get-Field $_.fields 'speed_shake_enabled')) -eq 1
            }).Count -ne 0 -or
        @($poses | Where-Object {
                (Read-Integer (
                    Get-Field $_.fields 'speed_shake_pose_applied')) -eq 1
            }).Count -ne 0
    $speedShakeRequested = Read-Integer (
        Get-Field $session.hook_install 'speed_shake_requested')
    $speedShakeRequired =
        $speedShakeRequested -eq 1 -or
        $hasEnabledSpeedShakeTelemetry -or
        $speedShakeInstalls.Count -ne 0
    $speedTelemetryLines = @(
        @($updates) + @($poses) |
            Where-Object {
                $_.fields.Contains('speed_shake_enabled') -or
                $_.fields.Contains('speed_shake_factor')
            } |
            ForEach-Object { [int] $_.line })
    $firstSpeedTelemetryLine = if ($speedTelemetryLines.Count -ne 0) {
        [int] (($speedTelemetryLines | Measure-Object -Minimum).Minimum)
    } else {
        $null
    }
    $speedShakeInstall = Get-SpeedShakeInstallDiagnostics `
        $speedShakeInstalls $session.hook_install $speedShakeRequired `
        $firstSpeedTelemetryLine
    $firstUpdate = if ($updates.Count -ne 0) { $updates[0].timestamp } else { $null }
    $lastUpdate = if ($updates.Count -ne 0) { $updates[-1].timestamp } else { $null }
    $updateSamples = @(
        $updates |
            ForEach-Object { Read-Integer (Get-Field $_.fields 'sample') } |
            Where-Object { $null -ne $_ })
    $poseSamples = @(
        $poses |
            ForEach-Object { Read-Integer (Get-Field $_.fields 'sample') } |
            Where-Object { $null -ne $_ })
    $missingPoseSamples = @(
        $updateSamples |
            Where-Object { $poseSamples -notcontains $_ })
    $supportedProfilePoseDecisionGapSamples = @(
        $updates |
            Where-Object {
                $profile = Get-Field $_.fields 'target_profile'
                $policyEvaluated = Read-Integer (
                    Get-Field $_.fields 'policy_evaluated')
                $poseCalls = Read-Integer (
                    Get-Field $_.fields 'pose_calls')
                $profile -in @(
                    'road_drive',
                    'road_race',
                    'road_flee',
                    'motorcycle_drive_block',
                    'motorcycle_flee') -and
                    $poseCalls -gt 0 -and $policyEvaluated -ne 1
            } |
            ForEach-Object {
                Read-Integer (Get-Field $_.fields 'sample')
            } |
            Where-Object { $null -ne $_ })

    $sessionSummaries.Add([ordered] @{
        index = $session.index
        started_at = $session.started_at
        asi_sha256 = Get-Field $session.identity 'sha256'
        executable_profile = Get-Field $session.hook_install 'layout'
        hook_transaction = $session.hook_commit
        camera_hook = $session.hook_install
        camera_hook_status = Get-CameraHookStatus `
            $session.hook_install $speedShakeInstall
        speed_shake_install = $speedShakeInstall
        warnings = @($session.warnings)
        errors = @($session.errors)
        state_probe_capture = [ordered] @{
            count = $stateProbes.Count
            components = @(Get-UniqueValues $stateProbes 'component')
            subjects = @(Get-UniqueValues $stateProbes 'subject')
            physics_movers = @(Get-UniqueValues $stateProbes 'physics_mover')
            mover_vtable_rvas = @(Get-UniqueValues $stateProbes 'mover_vtable_rva')
            vehicle_classes = @(Get-UniqueValues $stateProbes 'vehicle_class')
            target_profiles = @(Get-UniqueValues $stateProbes 'target_profile')
            target_contexts = @(Get-UniqueValues $stateProbes 'target_context')
            target_symbols = @(Get-UniqueValues $stateProbes 'target_symbol')
            readable = @(Get-UniqueValues $stateProbes 'readable')
            active_fields_readable = @(
                Get-UniqueValues $stateProbes 'active_fields_readable')
            source_weight_valid = @(
                Get-UniqueValues $stateProbes 'source_weight_valid')
            source_weights = @(
                Get-UniqueValues $stateProbes 'source_weight')
            inactive_state_sanitization_failures = @(
                Get-InactiveStateSanitizationFailures $stateProbes)
            base_drive_branch_readable = @(
                Get-UniqueValues $stateProbes 'base_drive_branch_readable')
            base_drive_branch_selected = @(
                Get-UniqueValues $stateProbes 'base_drive_branch_selected')
        }
        dynamic_capture = [ordered] @{
            update_count = $updates.Count
            desired_pose_count = $poses.Count
            first_update_at = $firstUpdate
            last_update_at = $lastUpdate
            missing_desired_pose_samples = $missingPoseSamples
            supported_profile_pose_decision_gap_samples =
                $supportedProfilePoseDecisionGapSamples
            threads = @(Get-UniqueValues $updates 'tid')
            components = @(Get-UniqueValues $updates 'component')
            subjects = @(Get-UniqueValues $updates 'subject')
            physics_movers = @(Get-UniqueValues $updates 'physics_mover')
            mover_vtable_rvas = @(Get-UniqueValues $updates 'mover_vtable_rva')
            vehicle_classes = @(Get-UniqueValues $updates 'vehicle_class')
            target_profiles = @(Get-UniqueValues $updates 'target_profile')
            target_contexts = @(Get-UniqueValues $updates 'target_context')
            target_symbols = @(Get-UniqueValues $updates 'target_symbol')
            base_drive_branch_readable = @(
                Get-UniqueValues $updates 'base_drive_branch_readable')
            base_drive_branch_selected = @(
                Get-UniqueValues $updates 'base_drive_branch_selected')
            state_transitions = @(Get-StateTransitions $updates)
            speed_shake = Get-SpeedShakeDiagnostics `
                $updates $poses $speedShakeInstall
            active_counts = [ordered] @{
                setter_called = Get-TruthyCount $updates 'setter_calls'
                lateral_parameter_mutation = Get-TruthyCount $updates 'mutation'
                dynamics_mutation = Get-TruthyCount $updates 'dynamics_mutation'
                desired_pose_mutation = Get-TruthyCount $poses 'mutation'
                manual_look = Get-TruthyCount $updates 'looking_around'
                look_behind = Get-TruthyCount $updates 'looking_back'
                aim_or_focus = Get-TruthyCount $updates 'aim_or_focus'
                reverse = Get-TruthyCount $updates 'in_reverse'
                handbrake = Get-TruthyCount $updates 'handbrake'
                eye_lock = Get-TruthyCount $updates 'eye_locked'
                look_lock = Get-TruthyCount $updates 'look_locked'
            }
            ranges = [ordered] @{
                dt = Get-NumericRange $updates 'dt'
                horizontal_input = Get-VectorComponentRange $updates 'input_post' 0
                vertical_input = Get-VectorComponentRange $updates 'input_post' 1
                mouse_vertical_accumulator = Get-VectorComponentRange $updates 'input_post' 2
                center_timer = Get-NumericRange $updates 'center_timer_post'
                manual_yaw = Get-NumericRange $updates 'manual_yaw_post'
                follow_yaw = Get-NumericRange $updates 'follow_yaw'
                desired_follow_yaw = Get-NumericRange $updates 'desired_yaw'
                average_yaw_rate = Get-NumericRange $updates 'yaw_rate_avg'
                automatic_pitch = Get-NumericRange $updates 'target_pitch'
                automatic_pitch_target = Get-NumericRange $updates 'pitch_target'
                manual_pitch_offset =
                    Get-NumericRange $updates 'manual_pitch_offset'
                signed_forward_speed_mps = Get-NumericRange $updates 'signed_forward_speed_mps'
                steering_input = Get-NumericRange $updates 'steering_input'
                desired_pose_manual_pitch_offset =
                    Get-NumericRange $poses 'manual_pitch_offset'
                stock_pose_distance = Get-NumericRange $poses 'stock_distance'
                stock_pose_yaw = Get-NumericRange $poses 'stock_yaw'
                stock_pose_pitch = Get-NumericRange $poses 'stock_pitch'
                pose_distance = Get-NumericRange $poses 'distance'
                pose_yaw = Get-NumericRange $poses 'yaw'
                pose_pitch = Get-NumericRange $poses 'pitch'
            }
        }
        onfoot_yaw = Get-OnFootYawDiagnostics $onfootHits
    })
}

$report = [ordered] @{
    schema_version = 2
    source_log = $resolvedLogPath
    source_sha256 = (Get-FileHash -Algorithm SHA256 -LiteralPath $resolvedLogPath).Hash
    sessions = @($sessionSummaries)
}

if ([string]::IsNullOrWhiteSpace($OutputPath)) {
    $resolvedOutputPath = [IO.Path]::ChangeExtension(
        $resolvedLogPath,
        '.vehicle-camera-trace.json')
} else {
    $resolvedOutputPath = [IO.Path]::GetFullPath($OutputPath)
}
$outputDirectory = [IO.Path]::GetDirectoryName($resolvedOutputPath)
if (-not [string]::IsNullOrWhiteSpace($outputDirectory) -and
    -not (Test-Path -LiteralPath $outputDirectory -PathType Container)) {
    $null = New-Item -ItemType Directory -Path $outputDirectory
}

$json = $report | ConvertTo-Json -Depth 12
[IO.File]::WriteAllText(
    $resolvedOutputPath,
    $json + [Environment]::NewLine,
    [Text.UTF8Encoding]::new($false))

foreach ($session in $sessionSummaries) {
    $capture = $session.dynamic_capture
    Write-Host (
        'Session {0} ({1}): {2} updates, {3} poses, {4} warnings, {5} errors' -f
            $session.index,
            $session.started_at,
            $capture.update_count,
            $capture.desired_pose_count,
            $session.warnings.Count,
            $session.errors.Count)
}
Write-Host "Vehicle-camera trace report: $resolvedOutputPath"
