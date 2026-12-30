// What the service promises about retries, verification and recorded usage.
#include "contract_support.hpp"

#include "resource_envelope/canonical.hpp"

using namespace contract;

namespace {

Envelope tenant(const std::string& id, Nanounits watts) {
  Envelope result = envelope(id, "tenant-a");
  result.revision = 0U;
  result.dimensions.push_back(limit(DimensionKind::PowerDrawWatts, watts));
  return result;
}

ReviseInput revision(const Envelope& target, std::uint64_t current, const std::string& key) {
  ReviseInput input;
  input.envelope = target;
  input.expected_current_revision = current;
  input.idempotency_key = key;
  input.requested_at = kNow;
  return input;
}

}  // namespace

RE_TEST(a_retry_is_answered_as_recorded_after_another_envelope_took_the_scope) {
  const Scratch scratch("takeover");
  const auto service = contract::open(scratch.path());
  RE_REQUIRE(service.ok());
  const Envelope first = tenant("first-envelope", 100U * kWatt);
  RE_REQUIRE(service.value()->declare(declaration(first, "declare-1")).ok());
  RE_REQUIRE(service.value()->record_usage(usage("first-envelope", 10U * kWatt, "principal-a", "usage-1")).ok());
  const EvaluationRequest asked = request(first, want(DimensionKind::PowerDrawWatts, 50U * kWatt), "ask-1");
  const Result<AuthorizeResult> granted = service.value()->authorize(asked);
  RE_REQUIRE(granted.ok());
  RE_REQUIRE(granted.value().evaluation.outcome == Outcome::Granted);

  TombstoneInput retire;
  retire.envelope_id = "first-envelope";
  retire.expected_current_revision = 1U;
  retire.reason = "replaced";
  retire.request_id = 1U;
  retire.requested_at = kNow;
  RE_REQUIRE(service.value()->tombstone(retire).ok());
  RE_REQUIRE(service.value()->declare(declaration(tenant("second-envelope", 5U * kWatt), "declare-2")).ok());

  const Result<AuthorizeResult> retried = service.value()->authorize(asked);
  RE_REQUIRE(retried.ok());
  RE_CHECK(retried.value().replayed);
  RE_CHECK_EQ(retried.value().record.decision_id, granted.value().record.decision_id);
  RE_CHECK_EQ(service.value()->statistics().value().decision_count, 1ULL);
}

RE_TEST(an_envelope_digest_alone_can_be_verified) {
  const Scratch scratch("verify-digest");
  const auto service = contract::open(scratch.path());
  RE_REQUIRE(service.ok());
  const Envelope target = tenant("tenant-a-envelope", 100U * kWatt);
  const Result<EnvelopeDeclaration> declared = service.value()->declare(declaration(target, "declare-1"));
  RE_REQUIRE(declared.ok());
  VerifyInput asked;
  asked.expected_envelope_digest = declared.value().record_digest;
  asked.at = kNow;
  const Result<VerifyResult> valid = service.value()->verify_authority(asked);
  RE_REQUIRE(valid.ok());
  RE_CHECK_EQ(valid.value().verdict.state, AuthorityState::Valid);
  RE_REQUIRE(service.value()->revise(revision(tenant("tenant-a-envelope", 80U * kWatt), 1U, "revise-1")).ok());
  const Result<VerifyResult> advanced = service.value()->verify_authority(asked);
  RE_REQUIRE(advanced.ok());
  RE_CHECK_EQ(advanced.value().verdict.state, AuthorityState::EnvelopeRevisionAdvanced);
}

RE_TEST(verification_answers_what_the_caller_expects) {
  const Scratch scratch("verify-expected");
  const auto service = contract::open(scratch.path());
  RE_REQUIRE(service.ok());
  const Envelope target = tenant("tenant-a-envelope", 100U * kWatt);
  const Result<EnvelopeDeclaration> declared = service.value()->declare(declaration(target, "declare-1"));
  RE_REQUIRE(declared.ok());
  RE_REQUIRE(service.value()->record_usage(usage("tenant-a-envelope", kWatt, "principal-a", "usage-1")).ok());
  const Result<AuthorizeResult> granted =
      service.value()->authorize(request(target, want(DimensionKind::PowerDrawWatts, 50U * kWatt), "ask-1"));
  RE_REQUIRE(granted.ok());
  VerifyInput asked;
  asked.decision_id = granted.value().record.decision_id;
  asked.at = kNow;
  RE_CHECK(service.value()->verify_authority(asked).value().verdict.valid());
  asked.expected_envelope_digest = declared.value().record_digest;
  asked.expected_envelope_revision = 1U;
  RE_CHECK(service.value()->verify_authority(asked).value().verdict.valid());
  asked.expected_envelope_revision = 2U;
  RE_CHECK_EQ(service.value()->verify_authority(asked).value().verdict.state,
              AuthorityState::EnvelopeRevisionAdvanced);
  asked.expected_envelope_revision.reset();
  asked.expected_envelope_digest = content_digest(target);
  RE_CHECK_EQ(service.value()->verify_authority(asked).value().verdict.state,
              AuthorityState::EnvelopeDigestChanged);
}

RE_TEST(a_policy_that_is_not_current_does_not_confirm_a_grant) {
  const Scratch scratch("verify-policy");
  const auto service = contract::open(scratch.path());
  RE_REQUIRE(service.ok());
  Envelope target = tenant("tenant-a-envelope", 100U * kWatt);
  Digest::Value bytes{};
  bytes[0] = 7U;
  target.policy_digest = Digest(bytes);
  RE_REQUIRE(service.value()->declare(declaration(target, "declare-1")).ok());
  RE_REQUIRE(service.value()->record_usage(usage("tenant-a-envelope", kWatt, "principal-a", "usage-1")).ok());
  EvaluationRequest question = request(target, want(DimensionKind::PowerDrawWatts, 50U * kWatt), "ask-1");
  question.policy.state = ResolutionState::Provided;
  question.policy.digest = target.policy_digest;
  const Result<AuthorizeResult> granted = service.value()->authorize(question);
  RE_REQUIRE(granted.ok());
  RE_REQUIRE(granted.value().evaluation.outcome == Outcome::Granted);
  VerifyInput asked;
  asked.decision_id = granted.value().record.decision_id;
  asked.at = kNow;
  asked.policy = question.policy;
  RE_CHECK(service.value()->verify_authority(asked).value().verdict.valid());
  for (const ResolutionState state : {ResolutionState::NotCurrent, ResolutionState::Unavailable}) {
    asked.policy = PolicyResolution{};
    asked.policy->state = state;
    RE_CHECK_EQ(service.value()->verify_authority(asked).value().verdict.state,
                AuthorityState::ContextBindingChanged);
  }
}

RE_TEST(a_key_names_one_declaration) {
  const Scratch scratch("declare-key");
  const auto service = contract::open(scratch.path());
  RE_REQUIRE(service.ok());
  RE_REQUIRE(service.value()->declare(declaration(tenant("tenant-a-envelope", 100U * kWatt), "declare-1")).ok());
  const Result<EnvelopeDeclaration> other =
      service.value()->declare(declaration(tenant("tenant-a-envelope", 90U * kWatt), "declare-1"));
  RE_REQUIRE(!other.ok());
  RE_CHECK_EQ(other.status().code(), StatusCode::IdempotencyConflict);
}

RE_TEST(a_retry_of_a_revision_that_was_dropped_reports_no_damage) {
  const Scratch scratch("dropped");
  const auto service = contract::open(scratch.path());
  RE_REQUIRE(service.ok());
  RE_REQUIRE(service.value()->declare(declaration(tenant("tenant-a-envelope", kWatt), "declare-1")).ok());
  const auto numbered = [](std::uint64_t index) {
    return revision(tenant("tenant-a-envelope", (index + 1U) * kWatt), index, "revise-" + std::to_string(index));
  };
  for (std::uint64_t index = 1U; index <= 70U; ++index) RE_REQUIRE(service.value()->revise(numbered(index)).ok());
  const Result<EnvelopeRevision> retried = service.value()->revise(numbered(1U));
  RE_REQUIRE(!retried.ok());
  RE_CHECK_NE(retried.status().code(), StatusCode::StoreCorrupt);
  const Result<EnvelopeRevision> recent = service.value()->revise(numbered(70U));
  RE_REQUIRE(recent.ok());
  RE_CHECK(recent.value().replayed);
}

RE_TEST(the_usage_of_the_facility_counts_against_the_facility) {
  const Scratch scratch("facility-usage");
  const auto service = contract::open(scratch.path());
  RE_REQUIRE(service.ok());
  Envelope target = tenant("tenant-a-envelope", 100U * kWatt);
  target.merge_policy = MergePolicy::TightestWins;
  Envelope facility = envelope("facility-envelope", "hall-one", EnvelopeScopeKind::Facility);
  facility.revision = 0U;
  facility.dimensions.push_back(limit(DimensionKind::PowerDrawWatts, 200U * kWatt));
  RE_REQUIRE(service.value()->declare(declaration(target, "declare-1")).ok());
  RE_REQUIRE(service.value()->declare(declaration(facility, "declare-2")).ok());
  RE_REQUIRE(service.value()->record_usage(usage("tenant-a-envelope", 1U * kWatt, "principal-a", "usage-1")).ok());
  RE_REQUIRE(service.value()->record_usage(usage("facility-envelope", 180U * kWatt, "hall", "usage-2")).ok());
  const auto ask = [&](Nanounits watts, const std::string& key) {
    EvaluationRequest asked = request(target, want(DimensionKind::PowerDrawWatts, watts), key);
    asked.facility_composition = FacilityComposition::ConjunctiveWithFacility;
    asked.facility_envelope_id = "facility-envelope";
    return service.value()->authorize(asked);
  };
  const Result<AuthorizeResult> granted = ask(20U * kWatt, "ask-1");
  RE_REQUIRE(granted.ok());
  RE_CHECK_EQ(granted.value().evaluation.outcome, Outcome::Granted);
  const Result<AuthorizeResult> denied = ask(21U * kWatt, "ask-2");
  RE_REQUIRE(denied.ok());
  RE_CHECK_EQ(denied.value().evaluation.outcome, Outcome::Denied);
}

RE_TEST(a_limit_for_each_principal_counts_that_principal_alone) {
  const Scratch scratch("per-principal");
  const auto service = contract::open(scratch.path());
  RE_REQUIRE(service.ok());
  Envelope target = tenant("tenant-a-envelope", 100U * kWatt);
  target.dimensions.front().indexing = DimensionIndexing::PerPrincipal;
  RE_REQUIRE(service.value()->declare(declaration(target, "declare-1")).ok());
  RE_REQUIRE(service.value()->record_usage(usage("tenant-a-envelope", 90U * kWatt, "principal-a", "usage-1")).ok());
  RE_REQUIRE(service.value()->record_usage(usage("tenant-a-envelope", 10U * kWatt, "principal-b", "usage-2")).ok());
  const auto ask = [&](const std::string& principal, const std::string& key) {
    return service.value()
        ->authorize(request(target, want(DimensionKind::PowerDrawWatts, 50U * kWatt, principal), key))
        .value()
        .evaluation.outcome;
  };
  RE_CHECK_EQ(ask("principal-b", "ask-1"), Outcome::Granted);
  RE_CHECK_EQ(ask("principal-a", "ask-2"), Outcome::Denied);
  RE_CHECK_EQ(ask("", "ask-3"), Outcome::Indeterminate);
}

RE_TEST(text_that_is_not_text_is_refused) {
  const Scratch scratch("text");
  const auto service = contract::open(scratch.path());
  RE_REQUIRE(service.ok());
  RE_REQUIRE(service.value()->declare(declaration(tenant("tenant-a-envelope", kWatt), "declare-1")).ok());
  TombstoneInput retire;
  retire.envelope_id = "tenant-a-envelope";
  retire.reason = "broken \xC3\x28";
  retire.request_id = 1U;
  retire.requested_at = kNow;
  RE_CHECK(!service.value()->tombstone(retire).ok());
  Envelope other = tenant("tenant-b-envelope", kWatt);
  other.scope.identity.id = "tenant-b";
  other.provenance.reason = "broken \xC3\x28";
  RE_CHECK(!service.value()->declare(declaration(other, "declare-2")).ok());
  UsageInput input = usage("tenant-a-envelope", kWatt, "principal-a", "usage-1");
  input.deltas.front().source = "broken \xC3\x28";
  RE_CHECK(!service.value()->record_usage(input).ok());
}
