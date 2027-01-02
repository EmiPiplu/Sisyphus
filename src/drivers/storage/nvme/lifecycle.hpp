#pragma once

namespace drivers::nvme {

    class CommandGuard {
    public:
        CommandGuard();
        ~CommandGuard();

        CommandGuard(const CommandGuard&) = delete;

        CommandGuard& operator=(
            const CommandGuard&
        ) = delete;

        bool entered() const {
            return entered_;
        }

    private:
        bool entered_ = false;
    };

    bool shutdown_admin_allowed();

    bool shutdown_all();

}