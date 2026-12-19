
#include "internal.hpp"

#import <AppKit/AppKit.h>

namespace slash::accessibility {

bool voice_over_running() {
    return [[NSWorkspace sharedWorkspace] isVoiceOverEnabled] == YES;
}

}
