#ifndef CK_BROWSER_IPC_SERVER_H
#define CK_BROWSER_IPC_SERVER_H

#include <string>

std::string ck_browser_ipc_default_socket_path();

/* Attempts to connect to an already-running primary ck-browser instance and
 * send "OPEN <url>\n" (or "RAISE\n" if url is empty). Returns true on success. */
bool ck_browser_ipc_try_send_url(const std::string &socket_path, const std::string &url);

/* Starts listening on a Unix domain socket (cleaning up any stale socket that
 * cannot be connected to). Returns the listening fd >= 0 on success, or -1. */
int ck_browser_ipc_start_server(const std::string &socket_path);

/* Accepts one pending client connection on listen_fd and reads a single command
 * line. Sets *out_url (empty if RAISE) and returns true if a valid message arrived. */
bool ck_browser_ipc_accept_message(int listen_fd, std::string *out_url);

void ck_browser_ipc_stop_server(int listen_fd, const std::string &socket_path);

#endif // CK_BROWSER_IPC_SERVER_H
