#pragma once
#include "unite_ban/UniteBan.h"
#include <ll/api/mod/NativeMod.h>

namespace unite_ban {

class Entry {

public:
    static Entry& getInstance();

    Entry() : mSelf(*ll::mod::NativeMod::current()) {}

    [[nodiscard]] ll::mod::NativeMod&        getSelf() const { return mSelf; }

    bool load();
    bool enable();
    bool disable();
    bool unload();

private:
    ll::mod::NativeMod&       mSelf;
};

} // namespace unite_ban