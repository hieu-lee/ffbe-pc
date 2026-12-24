// The game server and the game files, as the Java side of the app reaches them.
#pragma once
#include <functional>
#include <string>
#include <vector>

struct LocalReply {
    int status = -1;
    std::vector<std::pair<std::string, std::string>> headers;
    std::string body;
};
// Asks the server inside libgame.so (NativeRules.request).
LocalReply server_request(const std::string& method, const std::string& path, const std::string& body, const std::string& content_type);
// A file below files/, or the server.
LocalReply local_request(const std::string& method, const std::string& url, const std::string& body, const std::string& content_type);
std::string local_file(const std::string& url_path);  // guest path of an existing file, or empty
std::string url_path(const std::string& url, bool with_query = false);
std::string url_decode(const std::string& s);
std::string mime_type(const std::string& path);
bool materialize(const std::string& url_path, const std::string& guest_destination);  // stores a server reply as a file
// Runs work on threads that may call guest code, one job after the other for each queue: the app
// loads its files that way too, and the game expects one answer at a time.
enum class Queue { files, resources, saves };
void run_in_background(Queue queue, std::function<void()> work);
