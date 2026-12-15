// ssh_script install: the scp and ssh command lines and the console window that runs them.
#pragma once
#include <string>
#include <vector>

namespace lhsync {
namespace setup {

// user@address text: exactly one '@', a non-empty user and address, no leading '-', and only letters, digits and .
bool ValidSshTarget(const std::string &target);
// File name of a manifest's install.file: letters, digits, . _ -; no leading '-' or '.'.
bool ValidFileName(const std::string &name);
// Relative script path of a manifest's install.script: letters, digits, . _ - /; no "..", no leading '/' or '-'.
bool ValidScriptPath(const std::string &path);

// scp arguments: <file> <target>:/tmp/
std::vector<std::string> ScpArgs(const std::string &file, const std::string &target);
// Command run on the headset: cd /tmp && tar -xzf <file> && cd <script folder> && sh ./<script name>
std::string RemoteCommand(const std::string &file, const std::string &script);
// ssh arguments: -t <target> <remote command>
std::vector<std::string> SshArgs(const std::string &target, const std::string &remote);

// Console script: scp "<file>" "<target>:/tmp/" && ssh "-t" "<target>" "<remote command>".
std::string ConsoleScript(const std::string &file, const std::string &script, const std::string &target);

// Opens the console window in parts_dir (the folder that holds file). false: *error holds the reason.
bool StartSshConsole(const std::string &parts_dir, const std::string &file, const std::string &script,
                     const std::string &target, std::string *error);

}  // namespace setup
}  // namespace lhsync
