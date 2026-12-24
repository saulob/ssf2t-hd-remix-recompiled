// A private D-Bus daemon with a stand-in file chooser portal on it, for file_dialog_tests. Like the real portal, it
// answers only the connection that asked and forgets a request whose connection ends. No desktop is involved.
#pragma once

#include <atomic>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <thread>

#include <dbus/dbus.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;

namespace fake_portal {

// A bus with no service files, so nothing installed on the machine can be started through it.
class Bus {
 public:
  explicit Bus(const std::string& folder) : socket_(folder + "/bus") {
    const std::string config = folder + "/bus.conf";
    std::ofstream(config) << "<!DOCTYPE busconfig PUBLIC \"-//freedesktop//DTD D-Bus Bus Configuration 1.0//EN\" "
                             "\"http://www.freedesktop.org/standards/dbus/1.0/busconfig.dtd\">\n<busconfig><type>session</type><listen>"
                          << address() << "</listen><auth>EXTERNAL</auth><policy context=\"default\"><allow send_destination=\"*\"/>"
                          << "<allow receive_sender=\"*\"/><allow own=\"*\"/></policy></busconfig>\n";
    const std::string option = "--config-file=" + config;
    const char* argv[] = {"dbus-daemon", option.c_str(), "--nofork", "--nopidfile", nullptr};
    if (posix_spawnp(&daemon_, "dbus-daemon", nullptr, nullptr, const_cast<char**>(argv), environ) != 0) daemon_ = 0;
    struct stat info;
    for (int i = 0; daemon_ && i < 500 && stat(socket_.c_str(), &info) != 0; ++i) usleep(10000);
    ready_ = daemon_ && stat(socket_.c_str(), &info) == 0;
  }
  ~Bus() {
    if (!daemon_) return;
    kill(daemon_, SIGTERM);
    waitpid(daemon_, nullptr, 0);
  }
  Bus(const Bus&) = delete;
  Bus& operator=(const Bus&) = delete;

  bool ready() const { return ready_; }
  std::string address() const { return "unix:path=" + socket_; }

 private:
  std::string socket_;
  pid_t daemon_ = 0;
  bool ready_ = false;
};

enum class Mode { kAnswer, kNoFileChooser, kSilent, kLeaves, kNeverAnswers };

class Portal {
 public:
  Portal(const Bus& bus, Mode mode, dbus_uint32_t code = 0, std::string uri = {}, dbus_uint32_t version = 4)
      : mode_(mode), code_(code), uri_(std::move(uri)), version_(version) {
    dbus_threads_init_default();
    connection_ = dbus_connection_open_private(bus.address().c_str(), nullptr);
    if (!connection_ || !dbus_bus_register(connection_, nullptr)) return;
    dbus_connection_set_exit_on_disconnect(connection_, false);
    dbus_bus_add_match(connection_, "type='signal',sender='org.freedesktop.DBus',member='NameOwnerChanged'", nullptr);
    ready_ = dbus_bus_request_name(connection_, "org.freedesktop.portal.Desktop", 0, nullptr) == DBUS_REQUEST_NAME_REPLY_PRIMARY_OWNER;
    thread_ = std::thread([this] { Serve(); });
  }
  ~Portal() {
    stop_ = true;
    if (thread_.joinable()) thread_.join();
    if (!connection_) return;
    dbus_connection_close(connection_);
    dbus_connection_unref(connection_);
  }
  Portal(const Portal&) = delete;
  Portal& operator=(const Portal&) = delete;

  bool ready() const { return ready_; }
  bool opened() const { return opened_; }
  bool caller_left() const { return caller_left_; }  // where the real portal closes the dialog
  bool directory() const { return directory_; }
  bool filters_valid() const { return filters_valid_; }

 private:
  void Send(DBusMessage* message) {
    dbus_connection_send(connection_, message, nullptr);
    dbus_connection_flush(connection_);
    dbus_message_unref(message);
  }

  void Serve() {
    while (!stop_ && dbus_connection_read_write(connection_, 20)) {
      while (DBusMessage* message = dbus_connection_pop_message(connection_)) {
        Handle(message);
        dbus_message_unref(message);
      }
    }
  }

  void Handle(DBusMessage* message) {
    if (dbus_message_is_signal(message, "org.freedesktop.DBus", "NameOwnerChanged")) {
      const char *name = "", *before = "", *after = "";
      dbus_message_get_args(message, nullptr, DBUS_TYPE_STRING, &name, DBUS_TYPE_STRING, &before, DBUS_TYPE_STRING, &after, DBUS_TYPE_INVALID);
      if (opened_ && caller_ == name && !*after) caller_left_ = true;
    } else if (dbus_message_is_method_call(message, "org.freedesktop.DBus.Properties", "Get")) {
      if (mode_ == Mode::kSilent) return;
      if (mode_ == Mode::kNoFileChooser) {
        Send(dbus_message_new_error(message, "org.freedesktop.DBus.Error.InvalidArgs", "No such interface"));
        return;
      }
      DBusMessage* reply = dbus_message_new_method_return(message);
      DBusMessageIter at, value;
      dbus_message_iter_init_append(reply, &at);
      dbus_message_iter_open_container(&at, DBUS_TYPE_VARIANT, "u", &value);
      dbus_message_iter_append_basic(&value, DBUS_TYPE_UINT32, &version_);
      dbus_message_iter_close_container(&at, &value);
      Send(reply);
    } else if (dbus_message_is_method_call(message, "org.freedesktop.portal.FileChooser", "OpenFile")) {
      ReadOptions(message);
      caller_ = dbus_message_get_sender(message);
      const char* handle = "/org/freedesktop/portal/desktop/request/fake/t1";
      DBusMessage* reply = dbus_message_new_method_return(message);
      dbus_message_append_args(reply, DBUS_TYPE_OBJECT_PATH, &handle, DBUS_TYPE_INVALID);
      Send(reply);
      opened_ = true;
      if (mode_ == Mode::kLeaves) dbus_bus_release_name(connection_, "org.freedesktop.portal.Desktop", nullptr);
      if (mode_ == Mode::kAnswer) Answer(handle);
    }
  }

  void Answer(const char* handle) {
    DBusMessage* signal = dbus_message_new_signal(handle, "org.freedesktop.portal.Request", "Response");
    dbus_message_set_destination(signal, caller_.c_str());
    DBusMessageIter at, options, entry, value, uris;
    dbus_message_iter_init_append(signal, &at);
    dbus_message_iter_append_basic(&at, DBUS_TYPE_UINT32, &code_);
    dbus_message_iter_open_container(&at, DBUS_TYPE_ARRAY, "{sv}", &options);
    if (!uri_.empty()) {
      const char *key = "uris", *uri = uri_.c_str();
      dbus_message_iter_open_container(&options, DBUS_TYPE_DICT_ENTRY, nullptr, &entry);
      dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &key);
      dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "as", &value);
      dbus_message_iter_open_container(&value, DBUS_TYPE_ARRAY, "s", &uris);
      dbus_message_iter_append_basic(&uris, DBUS_TYPE_STRING, &uri);
      dbus_message_iter_close_container(&value, &uris);
      dbus_message_iter_close_container(&entry, &value);
      dbus_message_iter_close_container(&options, &entry);
    }
    dbus_message_iter_close_container(&at, &options);
    Send(signal);
  }

  void ReadOptions(DBusMessage* message) {
    DBusMessageIter at, options, entry, value;
    if (!dbus_message_has_signature(message, "ssa{sv}")) return;
    dbus_message_iter_init(message, &at);
    dbus_message_iter_next(&at);
    dbus_message_iter_next(&at);
    dbus_message_iter_recurse(&at, &options);
    for (; dbus_message_iter_get_arg_type(&options) == DBUS_TYPE_DICT_ENTRY; dbus_message_iter_next(&options)) {
      const char* key = "";
      dbus_message_iter_recurse(&options, &entry);
      dbus_message_iter_get_basic(&entry, &key);
      dbus_message_iter_next(&entry);
      dbus_message_iter_recurse(&entry, &value);
      char* signature = dbus_message_iter_get_signature(&value);
      if (!std::strcmp(key, "directory")) directory_ = !std::strcmp(signature, "b");
      if (!std::strcmp(key, "filters")) filters_valid_ = !std::strcmp(signature, "a(sa(us))");
      dbus_free(signature);
    }
  }

  const Mode mode_;
  const dbus_uint32_t code_;
  const std::string uri_;
  const dbus_uint32_t version_;
  DBusConnection* connection_ = nullptr;
  std::string caller_;
  bool ready_ = false;
  std::atomic<bool> stop_{false}, opened_{false}, caller_left_{false}, directory_{false}, filters_valid_{false};
  std::thread thread_;
};

}  // namespace fake_portal
