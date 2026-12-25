#pragma once
// Back to the state of a process that has just started (see test_reset.cpp).

namespace nftest {

// The runner calls this before every test, so no test sees what another one left behind.
void reset_engine_state();

}  // namespace nftest
