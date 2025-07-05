#pragma once
#include <memory>

namespace unite_ban {

class UniteBan {
private:
    struct Impl;
    std::unique_ptr<Impl> mImpl;
    UniteBan();
    ~UniteBan();

public:
    static UniteBan& getInstance();
    void             enable();
    void             disable();
    Impl&            getImpl();
};

} // namespace unite_ban