// What a store promises: whatever was acknowledged can be opened again, and looking at a store
// changes nothing in it.
#include "contract_support.hpp"

#include <fstream>

#include "resource_envelope/store.hpp"

#if defined(_WIN32)
#include <windows.h>
#endif

using namespace contract;

namespace {

Envelope tenant(Nanounits watts) {
  Envelope result = envelope("tenant-a-envelope", "tenant-a");
  result.revision = 0U;
  result.dimensions.push_back(limit(DimensionKind::PowerDrawWatts, watts));
  return result;
}

std::vector<std::filesystem::path> segments(const std::filesystem::path& root) {
  std::vector<std::filesystem::path> found;
  for (const auto& entry : std::filesystem::directory_iterator(root / "segments")) found.push_back(entry.path());
  return found;
}

#if defined(_WIN32)
// Another program that looks at a file and does not let it be deleted meanwhile.
class Held {
 public:
  explicit Held(const std::filesystem::path& path)
      : handle_(::CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr)) {}
  ~Held() { release(); }
  Held(const Held&) = delete;
  Held& operator=(const Held&) = delete;
  [[nodiscard]] bool ok() const { return handle_ != INVALID_HANDLE_VALUE; }
  void release() {
    if (ok()) static_cast<void>(::CloseHandle(handle_));
    handle_ = INVALID_HANDLE_VALUE;
  }

 private:
  HANDLE handle_;
};
#endif

}  // namespace

RE_TEST(a_store_opens_after_many_revisions_and_a_compaction) {
  const Scratch scratch("many-revisions");
  Digest before;
  {
    const auto service = contract::open(scratch.path());
    RE_REQUIRE(service.ok());
    RE_REQUIRE(service.value()->declare(declaration(tenant(kWatt), "declare-1")).ok());
    for (std::uint64_t index = 1U; index <= 70U; ++index) {
      ReviseInput input;
      input.envelope = tenant((index + 1U) * kWatt);
      input.expected_current_revision = index;
      input.idempotency_key = "revise-" + std::to_string(index);
      input.requested_at = kNow;
      RE_REQUIRE(service.value()->revise(input).ok());
    }
    RE_REQUIRE(service.value()->compact().ok());
    before = service.value()->statistics().value().state_digest;
  }
  const auto again = contract::open(scratch.path(), OpenMode::OpenExisting);
  RE_REQUIRE(again.ok());
  RE_CHECK(again.value()->statistics().value().state_digest == before);
  RE_CHECK_EQ(again.value()->get_envelope("tenant-a-envelope").value().envelope.revision, 71ULL);
}

RE_TEST(a_class_that_cannot_be_read_back_is_not_published) {
  const Scratch scratch("long-class");
  {
    const auto service = contract::open(scratch.path());
    RE_REQUIRE(service.ok());
    RE_REQUIRE(service.value()->declare(declaration(tenant(kWatt), "declare-1")).ok());
    Envelope other = envelope("tenant-b-envelope", "tenant-b");
    other.revision = 0U;
    other.dimensions.push_back(limit(DimensionKind::RackExposureClass, kWatt));
    other.dimensions.back().compatibility_class = std::string(kCompatibilityClassMaxLength + 1U, 'a');
    RE_CHECK(!service.value()->declare(declaration(other, "declare-2")).ok());
  }
  RE_CHECK(contract::open(scratch.path(), OpenMode::OpenExisting).ok());
}

RE_TEST(a_source_that_cannot_be_read_back_is_not_published) {
  const Scratch scratch("long-source");
  {
    const auto service = contract::open(scratch.path());
    RE_REQUIRE(service.ok());
    RE_REQUIRE(service.value()->declare(declaration(tenant(kWatt), "declare-1")).ok());
    ObservationInput input;
    input.envelope_id = "tenant-a-envelope";
    input.idempotency_key = "observe-1";
    input.requested_at = kNow;
    ObservationEntry entry;
    entry.kind = DimensionKind::PowerDrawWatts;
    entry.status = MeasureStatus::Measured;
    entry.value = kWatt;
    entry.observed_at = kNow;
    entry.source = std::string(300U, 's');
    input.entries.push_back(entry);
    RE_CHECK(!service.value()->record_observation(input).ok());
  }
  RE_CHECK(contract::open(scratch.path(), OpenMode::OpenExisting).ok());
}

RE_TEST(a_record_staged_directly_is_read_back_before_it_is_accepted) {
  const Scratch scratch("staged");
  {
    const auto store = Store::open(scratch.path(), options(OpenMode::OpenOrCreate));
    RE_REQUIRE(store.ok());
    const Status status = store.value()->with_writer([](JournalSession& session) {
      EnvelopeDeclarationEntry entry;
      entry.envelope = tenant(kWatt);
      entry.envelope.revision = 1U;
      entry.envelope.dimensions.front().compatibility_class = std::string(60U, 'a');
      entry.idempotency_key = "declare-1";
      session.stage_envelope_declaration(entry);
      return session.failure();
    });
    RE_CHECK(!status.ok());
  }
  RE_CHECK(contract::open(scratch.path(), OpenMode::OpenExisting).ok());
}

RE_TEST(a_reader_leaves_an_unpublished_tail_where_it_is) {
  const Scratch scratch("reader-tail");
  {
    const auto service = contract::open(scratch.path());
    RE_REQUIRE(service.ok());
    RE_REQUIRE(service.value()->declare(declaration(tenant(kWatt), "declare-1")).ok());
  }
  const std::vector<std::filesystem::path> files = segments(scratch.path());
  RE_REQUIRE(!files.empty());
  {
    std::ofstream file(files.back(), std::ios::binary | std::ios::app);
    file << "half a frame";
  }
  const std::string before = contents(files.back());
  {
    const auto reader = contract::open(scratch.path(), OpenMode::ReadOnly);
    RE_REQUIRE(reader.ok());
    RE_CHECK(reader.value()->get_envelope("tenant-a-envelope").ok());
  }
  RE_CHECK(contents(files.back()) == before);
  // The next writer takes it away.
  RE_REQUIRE(contract::open(scratch.path(), OpenMode::OpenExisting).ok());
  RE_CHECK(contents(files.back()).size() < before.size());
}

RE_TEST(looking_for_a_store_creates_nothing) {
  const Scratch scratch("no-store");
  RE_REQUIRE(std::filesystem::create_directories(scratch.path()));
  for (const OpenMode mode : {OpenMode::ReadOnly, OpenMode::OpenExisting}) {
    const auto service = contract::open(scratch.path(), mode);
    RE_REQUIRE(!service.ok());
    RE_CHECK_EQ(service.status().code(), StatusCode::StoreNotFound);
    RE_CHECK(std::filesystem::is_empty(scratch.path()));
  }
}

#if defined(_WIN32)
RE_TEST(a_file_somebody_looks_at_does_not_fail_a_published_compaction) {
  const Scratch scratch("held-segment");
  const auto service = contract::open(scratch.path());
  RE_REQUIRE(service.ok());
  RE_REQUIRE(service.value()->declare(declaration(tenant(kWatt), "declare-1")).ok());
  const std::vector<std::filesystem::path> files = segments(scratch.path());
  RE_REQUIRE(!files.empty());
  Held held(files.back());
  RE_REQUIRE(held.ok());
  RE_CHECK(service.value()->compact().ok());
  RE_CHECK_EQ(service.value()->statistics().value().compaction_count, 1ULL);
  RE_CHECK(service.value()->get_envelope("tenant-a-envelope").ok());
  held.release();
  RE_CHECK(service.value()->compact().ok());
  RE_CHECK(!std::filesystem::exists(files.back()));
}

RE_TEST(a_file_somebody_looks_at_does_not_keep_a_store_shut) {
  const Scratch scratch("held-orphan");
  {
    const auto service = contract::open(scratch.path());
    RE_REQUIRE(service.ok());
    RE_REQUIRE(service.value()->declare(declaration(tenant(kWatt), "declare-1")).ok());
  }
  const std::filesystem::path orphan = scratch.path() / "segments" / segment_file_name(900U);
  { std::ofstream(orphan, std::ios::binary) << "left by a writer that died"; }
  Held held(orphan);
  RE_REQUIRE(held.ok());
  const auto service = contract::open(scratch.path(), OpenMode::OpenExisting);
  RE_REQUIRE(service.ok());
  RE_CHECK(service.value()->get_envelope("tenant-a-envelope").ok());
}
#endif
