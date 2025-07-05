#include "unite_ban/Entry.h"
#include <ll/api/mod/RegisterHelper.h>
#include <ll/api/i18n/I18n.h>

namespace unite_ban {

Entry& Entry::getInstance() {
    static Entry instance;
    return instance;
}

bool Entry::load() { return true; }

bool Entry::enable() {
    if (auto res = ll::i18n::getInstance().load(getSelf().getLangDir()); !res) {
        getSelf().getLogger().error(ll::i18n::getInstance().get("Failed to load language file", {}));
        res.error().log(getSelf().getLogger());
    }
    UniteBan::getInstance().enable();
    return true;
}
bool Entry::disable() {
    UniteBan::getInstance().disable();
    ll::i18n::getInstance().clear();
    return true;
}
bool Entry::unload() { return true; }

} // namespace unite_ban

LL_REGISTER_MOD(unite_ban::Entry, unite_ban::Entry::getInstance());