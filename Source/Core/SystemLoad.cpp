#include "SystemLoad.h"

#if JUCE_WINDOWS
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #include <windows.h>
#elif JUCE_MAC
 #include <mach/mach.h>
 #include <mach/mach_host.h>
#endif

namespace bal
{
    bool SystemLoad::read (juce::uint64& busy, juce::uint64& total)
    {
       #if JUCE_WINDOWS
        FILETIME idle, kernel, user;
        if (! GetSystemTimes (&idle, &kernel, &user)) return false;
        auto u64 = [] (FILETIME f) { return ((juce::uint64) f.dwHighDateTime << 32) | f.dwLowDateTime; };
        const auto i = u64 (idle), k = u64 (kernel), us = u64 (user);   // le temps noyau inclut l'inactivité
        total = k + us;
        busy = total - i;
        return true;
       #elif JUCE_MAC
        host_cpu_load_info_data_t info;
        mach_msg_type_number_t count = HOST_CPU_LOAD_INFO_COUNT;
        if (host_statistics (mach_host_self(), HOST_CPU_LOAD_INFO, (host_info_t) &info, &count) != KERN_SUCCESS) return false;
        const juce::uint64 u = info.cpu_ticks[CPU_STATE_USER], s = info.cpu_ticks[CPU_STATE_SYSTEM],
                           n = info.cpu_ticks[CPU_STATE_NICE], id = info.cpu_ticks[CPU_STATE_IDLE];
        busy = u + s + n;
        total = busy + id;
        return true;
       #elif JUCE_LINUX || JUCE_BSD
        const auto line = juce::File ("/proc/stat").loadFileAsString().upToFirstOccurrenceOf ("\n", false, false);
        if (! line.startsWith ("cpu ")) return false;
        auto t = juce::StringArray::fromTokens (line.substring (4), " ", "");
        t.removeEmptyStrings();
        if (t.size() < 5) return false;
        juce::uint64 all = 0;
        for (int i = 0; i < juce::jmin (8, t.size()); ++i) all += (juce::uint64) t[i].getLargeIntValue();
        const juce::uint64 idle = (juce::uint64) t[3].getLargeIntValue() + (juce::uint64) t[4].getLargeIntValue();   // idle + iowait
        total = all;
        busy = all - idle;
        return true;
       #else
        juce::ignoreUnused (busy, total);
        return false;
       #endif
    }

}
