#pragma once
#include <switch.h>

namespace switchu::daemon::resources {
Result prepareHome();
bool homeSuspendPolicyActive();
void releaseHome();
Result prepareApplication(u64 programId);
void sampleApplication();
void releaseApplication();
}
