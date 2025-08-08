#include "unite_ban/Event.h"
#include <ll/api/event/Emitter.h>
#include <ll/api/event/EventRefObjSerializer.h>
#include <ll/api/reflection/Deserialization.h>
#include <ll/api/reflection/Serialization.h>

namespace mce {

template <class T, class J>
[[nodiscard]] inline ll::Expected<> deserialize(T& uuid, J const& j) noexcept
    requires(std::same_as<T, UUID>)
{
    if (j.is_string()) {
        if (auto res = UUID::fromString((std::string const&)j); res != UUID::EMPTY()) {
            uuid = res;
            return {};
        } else {
            return ll::makeStringError("invalid uuid");
        }
    } else {
        return ll::makeStringError("field must be a string");
    }
}

} // namespace mce

namespace unite_ban::event {

void CheckBanBaseEvent::serialize(CompoundTag& nbt) const {
    Event::serialize(nbt);
    nbt["source"]      = ll::event::serializeRefObj(getSource());
    nbt["request"]     = ll::event::serializeRefObj(getRequest());
    nbt["requestData"] = ll::reflection::serialize<CompoundTagVariant>(getRequestData()).value();
}
void CheckBanBaseEvent::deserialize(CompoundTag const& nbt) {
    Event::deserialize(nbt);
    getRequestData() = ll::reflection::deserialize_to<RequestData>(nbt["requestData"]).value();
}
NetworkIdentifier const& CheckBanBaseEvent::getSource() const { return mSource; }
ConnectionRequest const& CheckBanBaseEvent::getRequest() const { return mRequest; }
RequestData&             CheckBanBaseEvent::getRequestData() const { return mRequestData; }

void CheckBanFailEvent::serialize(CompoundTag& nbt) const {
    Cancellable::serialize(nbt);
    nbt["reason"] = getReason();
}
void CheckBanFailEvent::deserialize(CompoundTag const& nbt) {
    Cancellable::deserialize(nbt);
    getReason() = nbt["reason"];
}
std::string& CheckBanFailEvent::getReason() const { return mReason; }

void CheckBanErrorEvent::serialize(CompoundTag& nbt) const {
    Cancellable::serialize(nbt);
    nbt["error"] = getError().error().message();
}
ll::Expected<> const& CheckBanErrorEvent::getError() const { return mError; }

class UniteBanEventEmitter : public ll::event::Emitter<
                                 [](auto&&...) { return nullptr; },
                                 TryCheckBanEvent,
                                 CheckBanPassEvent,
                                 CheckBanFailEvent,
                                 CheckBanErrorEvent> {};

} // namespace unite_ban::event