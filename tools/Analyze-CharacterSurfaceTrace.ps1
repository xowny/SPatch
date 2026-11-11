[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [ValidateNotNullOrEmpty()]
    [string] $LogPath,

    [Parameter(Mandatory = $true)]
    [ValidateNotNullOrEmpty()]
    [string] $OutputPath
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$requiredFields = @(
    'scope', 'component_valid', 'render_valid', 'copied_valid', 'copied_causal', 'finite',
    'velocity_valid', 'speed', 'combat_valid', 'combat', 'weather',
    'wet_surface', 'wet_surface_uid', 'water_generation', 'water_contact', 'component_wetness',
    'component_sweat', 'staged_wetness', 'staged_sweat',
    'consumer_wetness', 'consumer_sweat', 'copied_wetness', 'copied_sweat')
$integerFields = @(
    'component_valid', 'render_valid', 'copied_valid', 'copied_causal', 'finite',
    'velocity_valid', 'combat_valid', 'combat', 'wet_surface', 'water_contact')
$requiredFiniteFloatFields = @(
    'speed', 'weather', 'component_wetness', 'component_sweat',
    'staged_wetness', 'staged_sweat')
$noncausalFloatFields = @(
    'consumer_wetness', 'consumer_sweat', 'copied_wetness', 'copied_sweat')
$legacyExertionIntegerFields = @(
    'vehicle_state_valid', 'in_vehicle', 'velocity_candidate', 'exerting')
$currentExertionIntegerFields = @('decision_sampled')
$currentExertionFloatFields = @('run_speed_threshold')

function Convert-FiniteFloat([string] $Text, [ref] $Value) {
    $parsed = 0.0
    if (-not [double]::TryParse(
            $Text,
            [Globalization.NumberStyles]::Float,
            [Globalization.CultureInfo]::InvariantCulture,
            [ref] $parsed) -or
        [double]::IsNaN($parsed) -or [double]::IsInfinity($parsed)) {
        return $false
    }
    $Value.Value = $parsed
    return $true
}

$records = [Collections.Generic.List[object]]::new()
$malformedLines = [Collections.Generic.List[int]]::new()
$missingChannelLines = [Collections.Generic.List[int]]::new()
$nonfiniteNoncausalLines = [Collections.Generic.List[int]]::new()
$lines = [IO.File]::ReadAllLines((Resolve-Path -LiteralPath $LogPath))
for ($index = 0; $index -lt $lines.Count; ++$index) {
    $line = $lines[$index]
    if ($line -notmatch '(?:^|\s)character_surface\s') {
        continue
    }

    $fields = @{}
    foreach ($match in [regex]::Matches($line, '(?<key>[A-Za-z_]+)=(?<value>\S+)')) {
        $fields[$match.Groups['key'].Value] = $match.Groups['value'].Value
    }
    $missing = @($requiredFields | Where-Object { -not $fields.ContainsKey($_) })
    if ($missing.Count -ne 0) {
        $missingChannelLines.Add($index + 1)
        continue
    }
    $presentLegacyExertionFields = @(
        $legacyExertionIntegerFields | Where-Object { $fields.ContainsKey($_) })
    $presentCurrentExertionFields = @(
        @($currentExertionIntegerFields + $currentExertionFloatFields) |
            Where-Object { $fields.ContainsKey($_) })
    $exertionContractVersion = 0
    if ($presentLegacyExertionFields.Count -eq 0 -and
        $presentCurrentExertionFields.Count -eq 0) {
        $exertionContractVersion = 0
    } elseif ($presentLegacyExertionFields.Count -eq
                  $legacyExertionIntegerFields.Count -and
              $presentCurrentExertionFields.Count -eq 0) {
        $exertionContractVersion = 1
    } elseif ($presentLegacyExertionFields.Count -eq
                  $legacyExertionIntegerFields.Count -and
              $presentCurrentExertionFields.Count -eq
                  ($currentExertionIntegerFields.Count +
                   $currentExertionFloatFields.Count)) {
        $exertionContractVersion = 2
    } else {
        $missingChannelLines.Add($index + 1)
        continue
    }
    $hasExertionTelemetry = $exertionContractVersion -ne 0

    $values = [ordered] @{}
    $rawNoncausal = [ordered] @{}
    $noncausalValidity = [ordered] @{}
    $valid = $fields.scope -eq 'player'
    $values.scope = $fields.scope
    $values.exertion_contract_version = $exertionContractVersion
    foreach ($name in $integerFields) {
        $parsed = 0
        if (-not [int]::TryParse($fields[$name], [ref] $parsed) -or
            ($parsed -ne 0 -and $parsed -ne 1)) {
            $valid = $false
        }
        $values[$name] = $parsed
    }
    if ($hasExertionTelemetry) {
        foreach ($name in $legacyExertionIntegerFields) {
            $parsed = 0
            if (-not [int]::TryParse($fields[$name], [ref] $parsed) -or
                ($parsed -ne 0 -and $parsed -ne 1)) {
                $valid = $false
            }
            $values[$name] = $parsed
        }
    }
    if ($exertionContractVersion -eq 2) {
        foreach ($name in $currentExertionIntegerFields) {
            $parsed = 0
            if (-not [int]::TryParse($fields[$name], [ref] $parsed) -or
                ($parsed -ne 0 -and $parsed -ne 1)) {
                $valid = $false
            }
            $values[$name] = $parsed
        }
        foreach ($name in $currentExertionFloatFields) {
            $parsed = 0.0
            if (-not (Convert-FiniteFloat $fields[$name] ([ref] $parsed)) -or
                $parsed -lt 0.0 -or $parsed -gt 100.0) {
                $valid = $false
                $values[$name] = $null
            } else {
                $values[$name] = $parsed
            }
        }
    }
    # New logs state this explicitly. Older schema-v1 captures omitted it but
    # used the same pre-bridge, noncausal slots, so absence also maps to zero.
    $consumerCausal = 0
    if ($fields.ContainsKey('consumer_causal')) {
        if (-not [int]::TryParse(
                $fields.consumer_causal, [ref] $consumerCausal) -or
            $consumerCausal -ne 0) {
            $valid = $false
        }
    }
    $values.consumer_causal = $consumerCausal
    foreach ($name in $requiredFiniteFloatFields) {
        $parsed = 0.0
        if (-not (Convert-FiniteFloat $fields[$name] ([ref] $parsed))) {
            $valid = $false
            $values[$name] = $null
        } else {
            $values[$name] = $parsed
        }
    }
    $hasNonfiniteNoncausal = $false
    foreach ($name in $noncausalFloatFields) {
        $rawNoncausal[$name] = $fields[$name]
        $parsed = 0.0
        $finite = Convert-FiniteFloat $fields[$name] ([ref] $parsed)
        $noncausalValidity["${name}_finite"] = [int] $finite
        if ($finite) {
            $values[$name] = $parsed
        } else {
            # Preserve an honest absence in the legacy value slot and retain the
            # exact source token in raw_noncausal. Zero would invent evidence.
            $values[$name] = $null
            $hasNonfiniteNoncausal = $true
        }
    }
    $uid = 0
    if ($fields.wet_surface_uid -notmatch '^0x[0-9A-Fa-f]{1,8}$') {
        $valid = $false
    } else {
        $uid = [Convert]::ToUInt32($fields.wet_surface_uid.Substring(2), 16)
    }
    $values.wet_surface_uid = $uid
    $waterGeneration = 0L
    if (-not [long]::TryParse($fields.water_generation, [ref] $waterGeneration) -or
        $waterGeneration -lt 0) {
        $valid = $false
    }
    $values.water_generation = $waterGeneration
    if (-not $valid) {
        $malformedLines.Add($index + 1)
        continue
    }
    if ($hasNonfiniteNoncausal) {
        $nonfiniteNoncausalLines.Add($index + 1)
    }
    $records.Add([pscustomobject] @{
            line = $index + 1
            values = [pscustomobject] $values
            raw_noncausal = [pscustomobject] $rawNoncausal
            noncausal_validity = [pscustomobject] $noncausalValidity
        })
}

$dryFightLines = [Collections.Generic.List[int]]::new()
$rainLines = [Collections.Generic.List[int]]::new()
$swimLines = [Collections.Generic.List[int]]::new()
$unclassifiedLines = [Collections.Generic.List[int]]::new()
$unavailableForInferenceLines = [Collections.Generic.List[int]]::new()
$aggregateFiniteZeroLines = [Collections.Generic.List[int]]::new()
$consumerNoncausalLines = [Collections.Generic.List[int]]::new()
$copiedUnavailableLines = [Collections.Generic.List[int]]::new()
$unsupportedCopiedCausalLines = [Collections.Generic.List[int]]::new()
$invalidWaterEventLines = [Collections.Generic.List[int]]::new()
$wetnessInDryFightLines = [Collections.Generic.List[int]]::new()
$sweatWithoutCombatObservationLines = [Collections.Generic.List[int]]::new()
$legacyExertionTelemetryLines = [Collections.Generic.List[int]]::new()
$legacyExertionContractLines = [Collections.Generic.List[int]]::new()
$unsampledExertionDecisionLines = [Collections.Generic.List[int]]::new()
$vehicleGateUnavailableLines = [Collections.Generic.List[int]]::new()
$vehicleSpeedCandidateLines = [Collections.Generic.List[int]]::new()
$vehicleSpeedGatedLines = [Collections.Generic.List[int]]::new()
$onFootSpeedExertionLines = [Collections.Generic.List[int]]::new()
$vehicleCombatOverrideLines = [Collections.Generic.List[int]]::new()
$exertionDecisionMismatchLines = [Collections.Generic.List[int]]::new()
$eligibleChannelMaxima = [Collections.Generic.List[object]]::new()
$seenWaterGenerations = [Collections.Generic.HashSet[long]]::new()
foreach ($record in $records) {
    $v = $record.values
    $consumerNoncausalLines.Add($record.line)
    if ($v.finite -eq 0) {
        $aggregateFiniteZeroLines.Add($record.line)
    }
    if ($v.copied_valid -eq 0 -or $v.copied_causal -eq 0) {
        $copiedUnavailableLines.Add($record.line)
    }
    if ($v.copied_causal -eq 1) {
        $unsupportedCopiedCausalLines.Add($record.line)
    }

    $hasExertionTelemetry =
        $null -ne $v.PSObject.Properties['vehicle_state_valid']
    if (-not $hasExertionTelemetry) {
        $legacyExertionTelemetryLines.Add($record.line)
    } elseif ($v.exertion_contract_version -eq 1) {
        $legacyExertionContractLines.Add($record.line)
    } elseif ($v.decision_sampled -eq 0) {
        $unsampledExertionDecisionLines.Add($record.line)
        if ($v.velocity_valid -ne 0 -or $v.speed -ne 0.0 -or
            $v.vehicle_state_valid -ne 0 -or $v.in_vehicle -ne 0 -or
            $v.velocity_candidate -ne 0 -or $v.combat_valid -ne 0 -or
            $v.combat -ne 0 -or $v.exerting -ne 0) {
            $exertionDecisionMismatchLines.Add($record.line)
        }
    } else {
        $expectedVelocityCandidate =
            $v.velocity_valid -eq 1 -and $v.speed -gt 0.0 -and
            $v.speed -ge [Math]::Max(0.0, $v.run_speed_threshold)
        if ($expectedVelocityCandidate -and $v.vehicle_state_valid -eq 0) {
            $vehicleGateUnavailableLines.Add($record.line)
        }
        if ($expectedVelocityCandidate) {
            $vehicleSpeedCandidateLines.Add($record.line)
        }
        $expectedExerting =
            ($expectedVelocityCandidate -and
             $v.vehicle_state_valid -eq 1 -and $v.in_vehicle -eq 0) -or
            ($v.combat_valid -eq 1 -and $v.combat -eq 1)
        if (($v.velocity_valid -eq 0 -and $v.speed -ne 0.0) -or
            ($v.combat_valid -eq 0 -and $v.combat -ne 0) -or
            ([int] $expectedVelocityCandidate) -ne $v.velocity_candidate -or
            ($v.vehicle_state_valid -eq 0 -and $v.in_vehicle -ne 0) -or
            ([int] $expectedExerting) -ne $v.exerting) {
            $exertionDecisionMismatchLines.Add($record.line)
        }
        if ($expectedVelocityCandidate -and
            $v.vehicle_state_valid -eq 1 -and $v.in_vehicle -eq 1 -and
            $v.combat_valid -eq 1 -and $v.combat -eq 0 -and
            $v.exerting -eq 0) {
            $vehicleSpeedGatedLines.Add($record.line)
        }
        if ($expectedVelocityCandidate -and
            $v.vehicle_state_valid -eq 1 -and $v.in_vehicle -eq 0 -and
            $v.exerting -eq 1) {
            $onFootSpeedExertionLines.Add($record.line)
        }
        if ($v.vehicle_state_valid -eq 1 -and $v.in_vehicle -eq 1 -and
            $v.combat_valid -eq 1 -and $v.combat -eq 1 -and
            $v.exerting -eq 1) {
            $vehicleCombatOverrideLines.Add($record.line)
        }
    }

    $coreAvailable =
        $v.component_valid -eq 1 -and $v.render_valid -eq 1 -and
        $v.combat_valid -eq 1 -and $v.velocity_valid -eq 1
    if (-not $coreAvailable) {
        $unavailableForInferenceLines.Add($record.line)
        continue
    }

    if ($v.water_contact -eq 1 -and
        ($v.water_generation -eq 0 -or -not $seenWaterGenerations.Add($v.water_generation))) {
        $invalidWaterEventLines.Add($record.line)
        continue
    }

    $scenario = 'unclassified'
    if ($v.water_contact -eq 1) {
        $scenario = 'swim'
        $swimLines.Add($record.line)
    } elseif ($v.combat -eq 0 -and ($v.weather -gt 0.05 -or $v.wet_surface -eq 1)) {
        $scenario = 'rain'
        $rainLines.Add($record.line)
    } elseif ($v.combat -eq 1 -and $v.weather -le 0.05 -and
              $v.wet_surface -eq 0 -and $v.water_contact -eq 0) {
        $scenario = 'dry_fight'
        $dryFightLines.Add($record.line)
    } else {
        $unclassifiedLines.Add($record.line)
    }

    $wetnessMaximum = (@(
            $v.component_wetness, $v.staged_wetness) |
            Measure-Object -Maximum).Maximum
    $sweatMaximum = (@(
            $v.component_sweat, $v.staged_sweat) |
            Measure-Object -Maximum).Maximum
    $eligibleChannelMaxima.Add([pscustomobject] @{
            line = $record.line
            wetness = $wetnessMaximum
            sweat = $sweatMaximum
            basis = 'component_and_staged_only'
        })
    if ($scenario -eq 'dry_fight' -and $wetnessMaximum -gt 0.05) {
        $wetnessInDryFightLines.Add($record.line)
    }
    if (($scenario -eq 'rain' -or $scenario -eq 'swim') -and
        $v.combat -eq 0 -and $sweatMaximum -gt 0.05) {
        $sweatWithoutCombatObservationLines.Add($record.line)
    }
}

$report = [ordered] @{
    schema_version = 1
    source = [IO.Path]::GetFullPath($LogPath)
    observed = [ordered] @{
        record_count = $records.Count
        records = @($records)
        malformed_lines = @($malformedLines)
        missing_channel_lines = @($missingChannelLines)
    }
    inference = [ordered] @{
        scenario_lines = [ordered] @{
            dry_fight = @($dryFightLines)
            rain = @($rainLines)
            swim = @($swimLines)
            unclassified = @($unclassifiedLines)
        }
        unavailable_for_inference_lines = @($unavailableForInferenceLines)
        eligible_channel_maxima = @($eligibleChannelMaxima)
        causal_channels = @(
            'component_wetness', 'component_sweat',
            'staged_wetness', 'staged_sweat')
        noncausal_channels = @(
            'consumer_wetness', 'consumer_sweat',
            'copied_wetness', 'copied_sweat')
        cross_channel_candidates = [ordered] @{
            wetness_during_dry_fight_lines = @($wetnessInDryFightLines)
            # Kept at its schema-v1 path for existing report consumers. This is
            # an observation, not a causal contamination candidate.
            sweat_without_combat_rain_or_swim_lines = @($sweatWithoutCombatObservationLines)
        }
        cross_channel_semantics = [ordered] @{
            wetness_during_dry_fight_lines = 'anomaly_candidate_from_causal_surface_channels'
            sweat_without_combat_rain_or_swim_lines = 'observation_only_noncausal'
        }
        exertion = [ordered] @{
            legacy_exertion_telemetry_lines = @($legacyExertionTelemetryLines)
            legacy_exertion_contract_lines = @($legacyExertionContractLines)
            unsampled_decision_lines = @($unsampledExertionDecisionLines)
            vehicle_gate_unavailable_lines = @($vehicleGateUnavailableLines)
            vehicle_speed_candidate_lines = @($vehicleSpeedCandidateLines)
            vehicle_speed_gated_lines = @($vehicleSpeedGatedLines)
            on_foot_speed_exertion_lines = @($onFootSpeedExertionLines)
            vehicle_combat_override_lines = @($vehicleCombatOverrideLines)
        }
        note = 'Scenario and dry-fight wetness contamination labels use only finite component_* and staged_* channels. Sweat observed without current combat during rain or swimming is noncausal telemetry: swimming exertion, scripted state, and persistence after velocity or combat inputs are valid explanations, so that legacy list never sets has_anomalies. consumer_* names are legacy aliases for raw pre-bridge +0x38/+0x3C material slots and consumer_causal must be zero when present. copied_* is unavailable unless copied_valid=1 and copied_causal=1. Neither raw group enters causal maxima. Current exertion telemetry is all-or-none and recomputes the velocity candidate from speed plus the logged threshold; unsampled and legacy-contract rows cannot satisfy vehicle-gate acceptance. An unavailable vehicle predicate is not itself an anomaly. raw_noncausal preserves exact tokens, while noncausal_validity identifies nonfinite raw slots.'
    }
    validation = [ordered] @{
        aggregate_finite_zero_lines = @($aggregateFiniteZeroLines)
        nonfinite_noncausal_lines = @($nonfiniteNoncausalLines)
        consumer_noncausal_lines = @($consumerNoncausalLines)
        copied_unavailable_lines = @($copiedUnavailableLines)
        unsupported_copied_causal_lines = @($unsupportedCopiedCausalLines)
        invalid_water_event_lines = @($invalidWaterEventLines)
        exertion_decision_mismatch_lines = @($exertionDecisionMismatchLines)
        has_anomalies = [int] (
            $malformedLines.Count -ne 0 -or $missingChannelLines.Count -ne 0 -or
            $unsupportedCopiedCausalLines.Count -ne 0 -or
            $invalidWaterEventLines.Count -ne 0 -or
            $exertionDecisionMismatchLines.Count -ne 0 -or
            $wetnessInDryFightLines.Count -ne 0)
    }
}

$parent = Split-Path -Parent ([IO.Path]::GetFullPath($OutputPath))
if ($parent) {
    [void] [IO.Directory]::CreateDirectory($parent)
}
$report | ConvertTo-Json -Depth 10 | Set-Content -LiteralPath $OutputPath -Encoding utf8
Write-Output "Character-surface trace report: $([IO.Path]::GetFullPath($OutputPath))"
