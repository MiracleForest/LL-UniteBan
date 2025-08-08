#pragma once
#include <ll/api/Expected.h>
#include <ll/api/event/Cancellable.h>
#include <mc/platform/UUID.h>

#ifndef UBAPI
#  ifdef UBA_EXPORT
#    define UBAPI [[maybe_unused]] LL_SHARED_EXPORT
#  else
#    define UBAPI [[maybe_unused]] LL_SHARED_IMPORT
#  endif
#endif

#ifndef UBNDAPI
#  define UBNDAPI [[nodiscard]] UBAPI
#endif

class NetworkIdentifier;
class ConnectionRequest;

namespace unite_ban::event {

struct RequestData {
    std::string name;
    std::string xuid;
    mce::UUID   uuid;
    std::string clientid;
    std::string pfid;
    std::string ip;
    std::string language;
};

class CheckBanBaseEvent : public ll::event::Event {
private:
    NetworkIdentifier const& mSource;
    ConnectionRequest const& mRequest;
    RequestData&             mRequestData;

protected:
    constexpr explicit CheckBanBaseEvent(
        NetworkIdentifier const& source,
        ConnectionRequest const& request,
        RequestData&             requestData
    )
    : mSource(source),
      mRequest(request),
      mRequestData(requestData) {}

public:
    UBAPI void                       serialize(CompoundTag&) const override;
    UBAPI void                       deserialize(CompoundTag const&) override;
    UBNDAPI NetworkIdentifier const& getSource() const;
    UBNDAPI ConnectionRequest const& getRequest() const;
    UBNDAPI RequestData&             getRequestData() const;
};

class TryCheckBanEvent final : public ll::event::Cancellable<CheckBanBaseEvent> {
public:
    constexpr explicit TryCheckBanEvent(
        NetworkIdentifier const& source,
        ConnectionRequest const& request,
        RequestData&             requestData
    )
    : Cancellable(source, request, requestData) {}
};

class CheckBanPassEvent final : public CheckBanBaseEvent {
public:
    constexpr explicit CheckBanPassEvent(
        NetworkIdentifier const& source,
        ConnectionRequest const& request,
        RequestData&             requestData
    )
    : CheckBanBaseEvent(source, request, requestData) {}
};

class CheckBanFailEvent final : public ll::event::Cancellable<CheckBanBaseEvent> {
private:
    std::string& mReason;

public:
    constexpr explicit CheckBanFailEvent(
        NetworkIdentifier const& source,
        ConnectionRequest const& request,
        RequestData&             requestData,
        std::string&             reason
    )
    : Cancellable(source, request, requestData),
      mReason(reason) {}

public:
    UBAPI void serialize(CompoundTag&) const override;
    UBAPI void deserialize(CompoundTag const&) override;
    UBNDAPI std::string& getReason() const;
};

class CheckBanErrorEvent final : public ll::event::Cancellable<CheckBanBaseEvent> {
private:
    ll::Expected<> const& mError;

public:
    constexpr explicit CheckBanErrorEvent(
        NetworkIdentifier const& source,
        ConnectionRequest const& request,
        RequestData&             requestData,
        ll::Expected<> const&    error
    )
    : Cancellable(source, request, requestData),
      mError(error) {}

public:
    UBAPI void serialize(CompoundTag&) const override;
    UBNDAPI ll::Expected<> const& getError() const;
};

} // namespace unite_ban::event