#include "unite_ban/Entry.h"
#include "unite_ban/UniteBan.h"
#include <ll/api/i18n/I18n.h>
#include <ll/api/mod/RegisterHelper.h>

namespace unite_ban {

Entry& Entry::getInstance() {
    static Entry instance;
    return instance;
}

bool Entry::load() { return true; }

bool Entry::enable() {
    using namespace ll::i18n_literals;
    if (auto res = ll::i18n::getInstance().load(getSelf().getLangDir()); !res) {
        getSelf().getLogger().error("Failed to load language file"_tr());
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