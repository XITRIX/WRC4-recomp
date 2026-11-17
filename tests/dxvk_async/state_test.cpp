#include "dxvk_async.h"
#include <atomic>
#include <cassert>
#include <chrono>
#include <thread>
#include <vector>
#include <iostream>
using namespace dxvk;
int main() {
  // All racing lookups share exactly one compiler job. A handle is published
  // before terminal-ready, so observing pending==0 cannot see a half write.
  DxvkAsyncPipelineJob job;
  std::atomic<unsigned> winners{0}, handle{0};
  std::vector<std::thread> threads;
  for (unsigned i=0;i<32;++i) threads.emplace_back([&] {
    if (job.claim()) {
      ++winners;
      std::this_thread::sleep_for(std::chrono::milliseconds(25));
      handle.store(42);
      job.finish(true);
    }
  });
  for (auto& t:threads) t.join();
  assert(winners==1 && handle==42);
  assert(job.state==DxvkAsyncPipelineJob::Ready && !job.claim());
  assert(g_dxvkAsyncCounters.queued==1 && g_dxvkAsyncCounters.pending==0);
  assert(g_dxvkAsyncCounters.ready==1 && g_dxvkAsyncCounters.failed==0);
  DxvkAsyncPipelineJob failed;
  assert(failed.claim()); failed.finish(false); failed.finish(false);
  assert(!failed.claim() && failed.state==DxvkAsyncPipelineJob::Failed);
  assert(g_dxvkAsyncCounters.failed==1 && g_dxvkAsyncCounters.pending==0);
  // Cancellation is terminal too: shutdown cannot strand pending or requeue.
  DxvkAsyncPipelineJob cancelled;
  assert(cancelled.claim()); cancelled.finish(false);
  assert(!cancelled.claim() && g_dxvkAsyncCounters.pending==0);

  DxvkAsyncAttachmentHistory h;
  constexpr unsigned color=1, depth=2, stencil=4;
  assert(!h.eligible(0,color));
  h.clear(0,color); assert(!h.eligible(0,color)); h.draw(0);
  h.clear(1,color); assert(!h.eligible(1,color)); h.draw(1);
  h.clear(2,color); assert(h.eligible(2,color));
  assert(!h.eligible(2,depth) && !h.eligible(2,color|depth));
  assert(!h.eligible(3,color)); // current-frame clear is mandatory
  h.skip(2); h.clear(3,color); assert(h.eligible(3,color)); // pending-only retry stays async
  h.clear(4,color); assert(!h.eligible(4,color)); // no prior draw or eligible skip
  h.draw(4); h.clear(9,color); assert(!h.eligible(9,color)); // stale target
  h.draw(9); h.clear(10,depth); h.draw(10); h.clear(11,depth);
  assert(!h.eligible(11,depth)); // all three establishing uses must clear depth
  h.draw(11); h.clear(12,depth); assert(h.eligible(12,depth));
  h.clear(12,stencil); assert(!h.eligible(12,depth|stencil)); // prior stencil not initialized
  h.draw(12); h.clear(13,depth|stencil); h.draw(13); h.clear(14,depth|stencil);
  assert(h.eligible(14,depth|stencil));
  h.draw(14); h.clear(15,0); assert(!h.eligible(15,depth)); // discard isn't clear
  DxvkAsyncAttachmentHistory rotated;
  rotated.clear(0,color); rotated.draw(0);
  rotated.clear(3,color); rotated.draw(3);
  rotated.clear(6,color); assert(rotated.eligible(6,color));
  DxvkAsyncAttachmentHistory erased;
  erased.clear(0,color); erased.draw(0); erased.clear(0,color);
  erased.clear(1,color); erased.draw(1); erased.clear(2,color);
  assert(!erased.eligible(2,color)); // erased frame0 cannot establish repetition
  DxvkAsyncAttachmentHistory empty;
  empty.clear(0,color); empty.clear(1,color); empty.clear(2,color);
  assert(!empty.eligible(2,color)); // clears without actual draw do not qualify
  DxvkAsyncAttachmentHistory oneShot;
  oneShot.clear(100,color); oneShot.draw(100);
  assert(!oneShot.eligible(100,color) && !oneShot.eligible(101,color));
  std::cout << "async job concurrency/publication/failure/cancel and target history passed\n";
}
