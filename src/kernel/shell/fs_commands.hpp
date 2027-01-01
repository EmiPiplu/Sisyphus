#pragma once

namespace kernel::shell {

    void command_ls(const char* args);
    void command_cd(const char* args);
    void command_pwd(const char* args);
    void command_cat(const char* args);

    void command_readhex(const char* args);
    void command_write(const char* args);

}