#ifndef RESOURCE_ENVELOPE_CONTRACT_SUPPORT_HPP
#define RESOURCE_ENVELOPE_CONTRACT_SUPPORT_HPP

#include "support/testing.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "resource_envelope/service.hpp"

namespace contract {

using namespace resource_envelope;

constexpr Nanounits kWatt = kNanounitsPerUnit;
constexpr Timestamp kNow = 1767225600000000000LL;

// A directory of its own below the working directory, removed with everything in it.
class Scratch {
 public:
  explicit Scratch(const std::string& name) {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    path_ = std::filesystem::current_path() / ("re-contract-" + name + "-" + std::to_string(stamp));
    std::error_code error;
    std::filesystem::remove_all(path_, error);
  }
  ~Scratch() {
    std::error_code error;
    std::filesystem::remove_all(path_, error);
  }
  Scratch(const Scratch&) = delete;
  Scratch& operator=(const Scratch&) = delete;
  [[nodiscard]] const std::filesystem::path& path() const { return path_; }

 private:
  std::filesystem::path path_;
};

inline std::string contents(const std::filesystem::path& path) {
  std::ostringstream text;
  const std::ifstream file(path, std::ios::binary);
  text << file.rdbuf();
  return text.str();
}

inline StoreOptions options(OpenMode mode) {
  StoreOptions result;
  result.mode = mode;
  return result;
}

inline Result<std::unique_ptr<EnvelopeService>> open(const std::filesystem::path& root,
                                                     OpenMode mode = OpenMode::OpenOrCreate) {
  return EnvelopeService::open(root, options(mode));
}

inline DimensionSpec limit(DimensionKind kind, Nanounits hard_limit) {
  DimensionSpec spec;
  spec.kind = kind;
  spec.hard_limit = hard_limit;
  return spec;
}

inline CommittedUsage measured(Nanounits value) {
  CommittedUsage usage;
  usage.status = MeasureStatus::Measured;
  usage.value = value;
  usage.observed_at = kNow;
  usage.source = "capacity-ledger";
  return usage;
}

inline Envelope envelope(const std::string& id, const std::string& identity,
                         EnvelopeScopeKind kind = EnvelopeScopeKind::Tenant) {
  Envelope result;
  result.id = id;
  result.revision = 1U;
  result.scope.kind = kind;
  result.scope.identity.id = identity;
  result.scope.identity.generation = 3U;
  result.site_id = "site-one";
  result.provenance.authority = "facility-authority";
  result.provenance.actor = "operator";
  result.provenance.declared_at = kNow;
  return result;
}

inline DimensionRequest want(DimensionKind kind, Nanounits quantity, const std::string& principal = "") {
  DimensionRequest request;
  request.kind = kind;
  request.quantity = quantity;
  request.principal = principal;
  return request;
}

inline EvaluationRequest request(const Envelope& target, DimensionRequest dimension,
                                 const std::string& key = "request-1") {
  EvaluationRequest result;
  result.scope = target.scope;
  result.at = kNow;
  result.idempotency_key = key;
  result.dimensions.push_back(std::move(dimension));
  return result;
}

inline DeclareInput declaration(const Envelope& target, const std::string& key) {
  DeclareInput input;
  input.envelope = target;
  input.idempotency_key = key;
  input.requested_at = kNow;
  return input;
}

inline UsageInput usage(const std::string& envelope_id, Nanounits amount, const std::string& principal,
                        const std::string& key) {
  UsageInput input;
  input.envelope_id = envelope_id;
  input.idempotency_key = key;
  input.requested_at = kNow;
  UsageDelta delta;
  delta.envelope_id = envelope_id;
  delta.kind = DimensionKind::PowerDrawWatts;
  delta.delta = static_cast<std::int64_t>(amount);
  delta.principal = principal;
  delta.recorded_at = kNow;
  delta.source = "capacity-ledger";
  input.deltas.push_back(delta);
  return input;
}

}  // namespace contract

#endif  // RESOURCE_ENVELOPE_CONTRACT_SUPPORT_HPP
