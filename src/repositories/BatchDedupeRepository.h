#pragma once
// BUG-024: durable batch dedupe so replayed batches are not re-ingested.
#include <string>

namespace acadia
{

class BatchDedupeRepository
{
  public:
    // Claim (run_id, batch_seq).  Returns true if this call created the row
    // (i.e. the batch is new), false if it was already seen (duplicate).
    bool claim(const std::string& run_id, int64_t batch_seq);
};

} // namespace acadia
