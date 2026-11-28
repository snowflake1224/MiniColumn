# Concurrency

## Model

One `ThreadPool` per query execution (when `--threads > 1`). A task = one row-group fragment. The calling thread submits all tasks, then collects the futures
**in row-group order**, merging as it goes.

## ThreadPool

* `std::thread` workers, one `std::mutex`-protected FIFO queue, one `std::condition_variable`. No lock-free structures, no work stealing.
* `submit(f)` wraps the callable in a `std::packaged_task` held by a `shared_ptr` (because `std::function` needs a copyable callable) and returns a `std::future`.
* Exceptions thrown in a task are captured by the future and rethrown by `get()`. The executor drains **every** future before rethrowing the first error, so no task outlives the data it references.
* `shutdown()` (also the destructor) stops accepting work, lets queued tasks finish, then joins. Submitting after shutdown throws `ExecutionError`.

## Why there is little synchronisation

Workers share only read-only state (the plan, the `McolReader`, the pruning decisions). Each task owns its buffers and its local `AggregateTable`.
The only synchronisation points are the queue and the futures. `McolReader::read_column_chunk` is safe to call concurrently (covered by `McolReader.ConcurrentChunkReadsAreSafe`).

## Determinism

Partials are merged in row-group order regardless of completion order, so output does not depend on scheduling.

## Verification and limits

* The test-suite has been run under ThreadSanitizer (`build/tsan`) with no reports, but TSan only proves the absence of races on executed paths.
* Speed-up is limited by memory bandwidth, the sequential merge/sort, and the machine: the recorded benchmarks were taken on a **2-hardware-thread** machine, so 4-thread
  rows there oversubscribe the cores and say little about scaling on bigger machines.
* Fixed one-pool-per-query; no inter-query scheduling or admission control.
