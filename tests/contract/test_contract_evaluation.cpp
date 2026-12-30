// What an evaluation promises: an unknown input is never a number, a facility envelope only adds
// constraints, and nothing a caller supplies loosens what an envelope declares.
#include "contract_support.hpp"

#include "resource_envelope/canonical.hpp"
#include "resource_envelope/time.hpp"

using namespace contract;

namespace {

EvaluationResult composed(const Envelope& tenant, const Envelope& facility, EvaluationRequest asked) {
  asked.facility_composition = FacilityComposition::ConjunctiveWithFacility;
  asked.facility_envelope_id = facility.id;
  EvaluationContext context;
  context.envelope = &tenant;
  context.facility_envelope = &facility;
  return evaluate_with_context(context, asked);
}

Envelope tenant_with_power(Nanounits limit_watts) {
  Envelope result = envelope("tenant-a-envelope", "tenant-a");
  result.dimensions.push_back(limit(DimensionKind::PowerDrawWatts, limit_watts));
  result.dimensions.back().committed = measured(0U);
  return result;
}

Envelope with_exposure() {
  Envelope result = envelope("tenant-a-envelope", "tenant-a");
  result.dimensions.push_back(limit(DimensionKind::RackExposureClass, kWatt));
  result.dimensions.back().compatibility_class = "class-a";
  return result;
}

EvaluationRequest for_exposure(const Envelope& target, const std::string& principal, UnitCount holders,
                               const std::string& holder) {
  DimensionRequest dimension = want(DimensionKind::RackExposureClass, kWatt, principal);
  dimension.compatibility_class = "class-a";
  EvaluationRequest result = request(target, dimension);
  Evidence item;
  item.kind = DimensionKind::RackExposureClass;
  ExclusiveDeclaration held;
  held.status = MeasureStatus::Measured;
  held.compatibility_class = holders == 0U ? "" : "class-a";
  held.holders = holders;
  held.holder_identity = holder;
  held.observed_at = kNow;
  held.source = "capacity-ledger";
  item.exclusive = held;
  result.evidence.items.push_back(item);
  return result;
}

EvaluationRequest for_budget(const Envelope& target, Nanounits supplied, Nanounits threshold) {
  EvaluationRequest result = request(target, want(DimensionKind::CoolingEnergyBudget, 0U));
  Evidence item;
  item.kind = DimensionKind::CoolingEnergyBudget;
  item.committed = measured(supplied);
  ThresholdDeclaration required;
  required.status = MeasureStatus::Measured;
  required.required = threshold;
  required.observed_at = kNow;
  required.source = "capacity-ledger";
  item.threshold = required;
  result.evidence.items.push_back(item);
  return result;
}

}  // namespace

RE_TEST(a_commitment_that_is_declared_unknown_is_not_zero) {
  Envelope target = tenant_with_power(100U * kWatt);
  target.dimensions.front().committed->status = MeasureStatus::Unknown;
  const EvaluationRequest asked = request(target, want(DimensionKind::PowerDrawWatts, 50U * kWatt));
  const EvaluationResult result = evaluate(target, asked);
  RE_CHECK_EQ(result.outcome, Outcome::Indeterminate);
  RE_CHECK_EQ(result.reason, StatusCode::IndeterminateUnknownCommitted);
  // Nor does it become a measured one when the envelope is stored and read back.
  const Result<Envelope> stored = decode_envelope(canonical_envelope(target));
  RE_REQUIRE(stored.ok());
  RE_CHECK_EQ(evaluate(stored.value(), asked).outcome, Outcome::Indeterminate);
}

RE_TEST(a_facility_without_the_dimension_adds_no_constraint) {
  const Envelope tenant = tenant_with_power(100U * kWatt);
  Envelope facility = envelope("facility-envelope", "hall-one", EnvelopeScopeKind::Facility);
  facility.dimensions.push_back(limit(DimensionKind::CoolingLoadWatts, 500U * kWatt));
  const EvaluationResult result =
      composed(tenant, facility, request(tenant, want(DimensionKind::PowerDrawWatts, 50U * kWatt)));
  RE_CHECK_EQ(result.outcome, Outcome::Granted);
  RE_REQUIRE(result.dimensions.size() == 1U);
  RE_CHECK(result.dimensions.front().residual == std::optional<Nanounits>(100U * kWatt));
}

RE_TEST(a_facility_limit_binds_the_tenant) {
  Envelope tenant = tenant_with_power(100U * kWatt);
  tenant.merge_policy = MergePolicy::TightestWins;
  Envelope facility = envelope("facility-envelope", "hall-one", EnvelopeScopeKind::Facility);
  facility.dimensions.push_back(limit(DimensionKind::PowerDrawWatts, 30U * kWatt));
  facility.dimensions.back().committed = measured(0U);
  const auto ask = [&](Nanounits watts) {
    return composed(tenant, facility, request(tenant, want(DimensionKind::PowerDrawWatts, watts)));
  };
  RE_CHECK_EQ(ask(50U * kWatt).outcome, Outcome::Denied);
  const EvaluationResult granted = ask(20U * kWatt);
  RE_CHECK_EQ(granted.outcome, Outcome::Granted);
  RE_REQUIRE(granted.dimensions.size() == 1U);
  RE_CHECK(granted.dimensions.front().limit == std::optional<Nanounits>(30U * kWatt));
}

RE_TEST(a_facility_envelope_outside_its_window_is_no_authority) {
  const Envelope tenant = tenant_with_power(100U * kWatt);
  Envelope facility = envelope("facility-envelope", "hall-one", EnvelopeScopeKind::Facility);
  facility.dimensions.push_back(limit(DimensionKind::CoolingLoadWatts, 500U * kWatt));
  const EvaluationRequest asked = request(tenant, want(DimensionKind::PowerDrawWatts, 50U * kWatt));
  facility.window.effective_until = kNow;
  RE_CHECK_EQ(composed(tenant, facility, asked).reason, StatusCode::ExpiredAuthority);
  facility.window.effective_until.reset();
  facility.window.effective_from = kNow + 1;
  RE_CHECK_EQ(composed(tenant, facility, asked).reason, StatusCode::EnvelopeNotCurrent);
}

RE_TEST(evidence_does_not_lower_a_required_threshold) {
  Envelope target = envelope("tenant-a-envelope", "tenant-a");
  target.dimensions.push_back(limit(DimensionKind::CoolingEnergyBudget, 100U * kWatt));
  const EvaluationResult result = evaluate(target, for_budget(target, 10U * kWatt, 5U * kWatt));
  RE_CHECK_EQ(result.outcome, Outcome::Denied);
  RE_REQUIRE(result.dimensions.size() == 1U);
  RE_CHECK(result.dimensions.front().required_threshold == std::optional<Nanounits>(100U * kWatt));
}

RE_TEST(evidence_raises_a_required_threshold) {
  Envelope target = envelope("tenant-a-envelope", "tenant-a");
  target.dimensions.push_back(limit(DimensionKind::CoolingEnergyBudget, 100U * kWatt));
  RE_CHECK_EQ(evaluate(target, for_budget(target, 150U * kWatt, 120U * kWatt)).outcome, Outcome::Granted);
  RE_CHECK_EQ(evaluate(target, for_budget(target, 110U * kWatt, 120U * kWatt)).outcome, Outcome::Denied);
}

RE_TEST(another_principal_of_the_same_class_does_not_share_an_exclusive_dimension) {
  const Envelope target = with_exposure();
  const EvaluationResult other = evaluate(target, for_exposure(target, "principal-b", 1U, "principal-a"));
  RE_CHECK_EQ(other.outcome, Outcome::Denied);
  RE_CHECK_EQ(other.reason, StatusCode::RejectedExclusiveConflict);
  RE_CHECK_EQ(evaluate(target, for_exposure(target, "principal-a", 2U, "principal-a")).outcome, Outcome::Denied);
  RE_CHECK_EQ(evaluate(target, for_exposure(target, "principal-a", 1U, "")).outcome, Outcome::Indeterminate);
}

RE_TEST(the_holder_of_an_exclusive_dimension_keeps_it) {
  const Envelope target = with_exposure();
  RE_CHECK_EQ(evaluate(target, for_exposure(target, "principal-a", 1U, "principal-a")).outcome, Outcome::Granted);
  RE_CHECK_EQ(evaluate(target, for_exposure(target, "principal-b", 0U, "")).outcome, Outcome::Granted);
}

RE_TEST(the_declared_level_is_reported_in_levels) {
  Envelope target = envelope("tenant-a-envelope", "tenant-a");
  target.dimensions.push_back(limit(DimensionKind::RedundancyLevel, 2U * kWatt));
  DimensionRequest dimension = want(DimensionKind::RedundancyLevel, 0U);
  dimension.level = 2U;
  dimension.operational_spare = true;
  EvaluationRequest asked = request(target, dimension);
  Evidence item;
  item.kind = DimensionKind::RedundancyLevel;
  item.committed = measured(3U * kWatt);
  asked.evidence.items.push_back(item);
  const EvaluationResult result = evaluate(target, asked);
  RE_CHECK_EQ(result.outcome, Outcome::Granted);
  RE_REQUIRE(result.dimensions.size() == 1U);
  RE_CHECK_EQ(result.dimensions.front().declared_level, 3U);
}

RE_TEST(a_foreign_identity_generation_is_refused_without_a_bound_digest) {
  const Envelope target = tenant_with_power(100U * kWatt);
  EvaluationRequest asked = request(target, want(DimensionKind::PowerDrawWatts, 50U * kWatt));
  asked.identity.identity = target.scope.identity;
  RE_CHECK_EQ(evaluate(target, asked).outcome, Outcome::Granted);
  ++asked.identity.identity.generation;
  const EvaluationResult result = evaluate(target, asked);
  RE_CHECK_EQ(result.outcome, Outcome::Denied);
  RE_CHECK_EQ(result.reason, StatusCode::IdentityBindingMismatch);
}

RE_TEST(two_classes_that_differ_are_never_merged) {
  Envelope first = envelope("tenant-a-envelope", "tenant-a");
  first.dimensions.push_back(limit(DimensionKind::RackExposureClass, 1U * kWatt));
  first.dimensions.back().compatibility_class = "class-a";
  Envelope second = envelope("facility-envelope", "hall-one", EnvelopeScopeKind::Facility);
  second.dimensions.push_back(limit(DimensionKind::RackExposureClass, 2U * kWatt));
  second.dimensions.back().compatibility_class = "class-b";
  const Result<MergeResult> merged = merge_envelopes(first, second, MergePolicy::TightestWins);
  RE_CHECK(!merged.ok());
  if (!merged.ok()) RE_CHECK_EQ(merged.status().code(), StatusCode::AmbiguousOverlap);
}

RE_TEST(a_composite_with_a_facility_constrains_the_tenant) {
  // The identifiers sort both ways round, and neither order makes the composite the facility's.
  for (const char* const id : {"a-tenant-envelope", "z-tenant-envelope"}) {
    Envelope tenant = envelope(id, "tenant-a");
    tenant.dimensions.push_back(limit(DimensionKind::PowerDrawWatts, 100U * kWatt));
    Envelope facility = envelope("facility-envelope", "hall-one", EnvelopeScopeKind::Facility);
    facility.dimensions.push_back(limit(DimensionKind::CoolingLoadWatts, 500U * kWatt));
    const Result<MergeResult> merged = merge_envelopes(tenant, facility, MergePolicy::TightestWins);
    RE_REQUIRE(merged.ok());
    RE_CHECK(merged.value().envelope.scope == tenant.scope);
    const Result<MergeResult> reversed = merge_envelopes(facility, tenant, MergePolicy::TightestWins);
    RE_REQUIRE(reversed.ok());
    RE_CHECK(canonical_envelope(reversed.value().envelope) == canonical_envelope(merged.value().envelope));
  }
}

RE_TEST(a_class_no_record_can_carry_is_refused) {
  Envelope target = with_exposure();
  EvaluationRequest asked = for_exposure(target, "principal-a", 0U, "");
  asked.dimensions.front().compatibility_class = std::string(kCompatibilityClassMaxLength + 1U, 'a');
  const EvaluationResult result = evaluate(target, asked);
  RE_CHECK_EQ(result.stage, RefusalStage::RequestValidation);
  RE_CHECK_EQ(result.reason, StatusCode::InvalidIdentifier);
}

RE_TEST(a_date_the_clock_cannot_hold_is_refused) {
  Timestamp at = 0;
  RE_CHECK(parse_timestamp("2262-01-01T00:00:00Z", at));
  RE_CHECK(at > 0);
  for (const char* const text : {"2263-01-01T00:00:00Z", "2600-01-01T00:00:00Z", "3000-06-01T00:00:00Z",
                                 "9999-12-31T23:59:59Z"}) {
    RE_CHECK(!parse_timestamp(text, at));
  }
}
