// Private D-Bus fake portal; never contacts the desktop or opens a picker.
#include "portal_capture.h"
#include "share_lifecycle.h"
#include "share_send.h"
#include <gio/gio.h>
#include <atomic>
#include <cstdio>
#include <vector>

using namespace zc;
static int failures=0;
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr,"line %d: %s\n",__LINE__,#c); ++failures; } } while (0)
template<class F> bool wait(F done) {
  // Dispatch the fake portal on this context; capture callbacks wake it from
  // the worker thread. The timeout is a failure bound, not a polling interval.
  bool expired=false;
  GSource* deadline=g_timeout_source_new_seconds(15);
  g_source_set_callback(deadline,[](gpointer data)->gboolean {
    *static_cast<bool*>(data)=true;
    return G_SOURCE_REMOVE;
  },&expired,nullptr);
  g_source_attach(deadline,g_main_context_default());
  while (!done() && !expired) g_main_context_iteration(nullptr,TRUE);
  g_source_destroy(deadline);
  g_source_unref(deadline);
  return done();
}
struct FakePortal {
  GTestDBus* test=g_test_dbus_new(G_TEST_DBUS_NONE);
  GDBusConnection* bus=nullptr;
  GDBusNodeInfo* xml=nullptr;
  GDBusMethodInvocation* held=nullptr;
  std::string request,session,destination;
  std::vector<guint> registrations;
  unsigned selects=0,disconnects=0;
  guint owner_subscription=0;
  bool hold_reply=false;
  FakePortal() {
    g_test_dbus_up(test);
    bus=g_dbus_connection_new_for_address_sync(g_test_dbus_get_bus_address(test),
      GDBusConnectionFlags(G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT|G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION),nullptr,nullptr,nullptr);
    xml=g_dbus_node_info_new_for_xml(R"(<node>
      <interface name='org.freedesktop.portal.ScreenCast'>
        <property name='version' type='u' access='read'/>
        <property name='AvailableSourceTypes' type='u' access='read'/>
        <property name='AvailableCursorModes' type='u' access='read'/>
        <method name='CreateSession'><arg type='a{sv}' direction='in'/><arg type='o' direction='out'/></method>
        <method name='SelectSources'><arg type='o' direction='in'/><arg type='a{sv}' direction='in'/><arg type='o' direction='out'/></method>
        <method name='Start'><arg type='o' direction='in'/><arg type='s' direction='in'/><arg type='a{sv}' direction='in'/><arg type='o' direction='out'/></method>
      </interface>
      <interface name='org.freedesktop.portal.Request'><method name='Close'/></interface>
      <interface name='org.freedesktop.portal.Session'><method name='Close'/></interface>
    </node>)",nullptr);
    register_path("/org/freedesktop/portal/desktop",0);
    // Close is fire-and-forget, immediately followed by client disconnect.
    // Under contention the bus may observe disconnect before forwarding Close.
    // Real portals also release requests/sessions when their owner disappears.
    owner_subscription=g_dbus_connection_signal_subscribe(bus,"org.freedesktop.DBus",
      "org.freedesktop.DBus","NameOwnerChanged","/org/freedesktop/DBus",nullptr,
      G_DBUS_SIGNAL_FLAGS_NONE,
      [](GDBusConnection*,const gchar*,const gchar*,const gchar*,const gchar*,GVariant* args,gpointer data) {
        auto* portal=static_cast<FakePortal*>(data);
        const char *name=nullptr,*previous=nullptr,*current=nullptr;
        g_variant_get(args,"(&s&s&s)",&name,&previous,&current);
        if (portal->destination==name && *previous && !*current) {
          portal->release_held();
          ++portal->disconnects;
        }
      },this,nullptr);
    // This round trip also orders the subscription before any capture starts.
    name("RequestName","org.freedesktop.portal.Desktop");
    name("RequestName","org.freedesktop.impl.portal.desktop.hyprland");
  }
  void name(const char* method,const char* value) {
    GVariant* result=g_dbus_connection_call_sync(bus,"org.freedesktop.DBus","/org/freedesktop/DBus",
      "org.freedesktop.DBus",method,std::string(method)=="RequestName"?g_variant_new("(su)",value,0):g_variant_new("(s)",value),
      nullptr,G_DBUS_CALL_FLAGS_NONE,2000,nullptr,nullptr);
    CHECK(result); if (result) g_variant_unref(result);
  }
  void register_path(const std::string& path,unsigned iface) {
    static const GDBusInterfaceVTable table={
      [](GDBusConnection*,const gchar* sender,const gchar*,const gchar*,const gchar* method,GVariant* args,GDBusMethodInvocation* inv,gpointer self) {
        static_cast<FakePortal*>(self)->call(sender,method,args,inv);
      },
      [](GDBusConnection*,const gchar*,const gchar*,const gchar*,const gchar* prop,GError**,gpointer)->GVariant* {
        return g_variant_new_uint32(std::string(prop)=="version"?6:3);
      },nullptr,{nullptr}};
    registrations.push_back(g_dbus_connection_register_object(bus,path.c_str(),xml->interfaces[iface],&table,this,nullptr,nullptr));
    CHECK(registrations.back()!=0);
  }
  void response(unsigned code,bool create=false) {
    GVariantBuilder result; g_variant_builder_init(&result,G_VARIANT_TYPE_VARDICT);
    if (create) g_variant_builder_add(&result,"{sv}","session_handle",g_variant_new_object_path(session.c_str()));
    CHECK(g_dbus_connection_emit_signal(bus,destination.c_str(),request.c_str(),"org.freedesktop.portal.Request","Response",
      g_variant_new("(ua{sv})",code,&result),nullptr));
    g_dbus_connection_flush_sync(bus,nullptr,nullptr);
  }
  void release_held() {
    if (!held) return;
    g_dbus_method_invocation_return_dbus_error(held,"org.freedesktop.portal.Error.Cancelled","closed");
    g_object_unref(held);
    held=nullptr;
  }
  void call(const char* sender,const char* method,GVariant* args,GDBusMethodInvocation* inv) {
    const std::string name=method;
    if (name=="Close") {
      // A late Close from an earlier client must not cancel the new picker.
      if (destination==sender) release_held();
      g_dbus_method_invocation_return_value(inv,nullptr); return;
    }
    destination=sender;
    GVariant* options=g_variant_get_child_value(args,g_variant_n_children(args)-1);
    const char* token=nullptr; g_variant_lookup(options,"handle_token","&s",&token);
    request=capture_detail::request_path(sender,token);
    register_path(request,1);
    if (name=="CreateSession") {
      g_variant_lookup(options,"session_handle_token","&s",&token);
      session=capture_detail::request_path(sender,token);
      session.replace(session.find("/request/"),9,"/session/");
      register_path(session,2);
      g_dbus_method_invocation_return_value(inv,g_variant_new("(o)",request.c_str()));
      response(0,true);
    } else {
      ++selects;
      if (hold_reply) held=G_DBUS_METHOD_INVOCATION(g_object_ref(inv));
      else g_dbus_method_invocation_return_value(inv,g_variant_new("(o)",request.c_str()));
    }
    g_variant_unref(options);
  }
  void closed() {
    g_dbus_connection_emit_signal(bus,destination.c_str(),session.c_str(),"org.freedesktop.portal.Session","Closed",
      g_variant_new("(a{sv})",nullptr),nullptr);
    g_dbus_connection_flush_sync(bus,nullptr,nullptr);
  }
  ~FakePortal() {
    release_held();
    g_dbus_connection_signal_unsubscribe(bus,owner_subscription);
    for (auto id:registrations) g_dbus_connection_unregister_object(bus,id);
    g_dbus_node_info_unref(xml);
    g_dbus_connection_close_sync(bus,nullptr,nullptr); g_object_unref(bus);
    g_test_dbus_down(test); g_object_unref(test);
  }
};
struct CaptureObserver : CaptureSink {
  std::atomic<unsigned> stops{0};
  unsigned request_closes=0,session_closes=0;
  bool failed=false;
  std::string note;
  void on_capture_status(const std::string& status) override {
    if (status=="portal closing org.freedesktop.portal.Request") ++request_closes;
    if (status=="portal closing org.freedesktop.portal.Session") ++session_closes;
  }
  void on_capture_frame(const Frame&) override {}
  void on_capture_stopped(const std::string& reason,bool error) override {
    note=reason; failed=error;
    ++stops; // publishes the result and close attempts to the test thread
    g_main_context_wakeup(g_main_context_default());
  }
};
static void portal_cases() {
  FakePortal portal;
  for (int mode=0;mode<7;++mode) {
    CaptureObserver observer;
    const unsigned before=portal.selects, disconnects=portal.disconnects;
    portal.hold_reply=(mode==1 || mode==3);
    {
      PortalCaptureOptions opts; opts.picker_timeout_seconds=mode==4?5:600;
      PortalCapture capture(observer,opts);
      capture.start(); capture.start();
      if (!wait([&] { return portal.selects>before; })) { CHECK(false); return; }
      CHECK(portal.selects==before+1);
      if (mode==0 || mode==1) portal.response(mode==0?1:2);
      if (mode==2) portal.closed();
      if (mode==3) capture.stop();  // while SelectSources has not even replied
      if (mode==5) portal.name("ReleaseName","org.freedesktop.impl.portal.desktop.hyprland");
      if (mode==6) portal.name("ReleaseName","org.freedesktop.portal.Desktop");
      if (!wait([&] { return observer.stops.load()>0; })) { CHECK(false); return; }
      CHECK(observer.failed==(mode==1 || mode==5 || mode==6));
      if (mode==4) CHECK(observer.note.find("timed out")!=std::string::npos);
      capture.stop();
    }
    CHECK(observer.stops==1);
    // Check the intended Close paths, then observe actual connection teardown.
    // Counting delivered Close calls races the sender's immediate disconnect.
    CHECK(observer.request_closes==unsigned(mode>=2 && mode<=5));
    CHECK(observer.session_closes==unsigned(mode!=2 && mode!=6));
    if (!wait([&] { return portal.disconnects>disconnects; })) { CHECK(false); return; }
    CHECK(!portal.held);
    if (mode==5) portal.name("RequestName","org.freedesktop.impl.portal.desktop.hyprland");
    std::printf("fake portal mode %d: %s\n",mode,observer.note.c_str());
    // Each iteration starts a fresh capture on the same portal after cleanup.
  }
}
static void transitions() {
  std::vector<ShareState> states;
  detail::ShareLifecycle state([&](ShareState s,const std::string&,const std::string& log) { states.push_back(s); std::puts(log.c_str()); });
  struct FakeCapture {
    detail::ShareLifecycle& state;
    int selects=0, closes=0, sdk_stops=0;
    bool registered=false;
    void start() { if (state.begin()) ++selects; }
    void format() { state.captured(); registered=true; }
    void send() { state.sending(); }
    void stop(const std::string& reason,bool sdk_stop_ok=true) {
      const bool was_registered=registered;
      state.finish([&] { ++closes; registered=false; CHECK(state.state()!=ShareState::Idle); },[&] {
        CHECK(!registered); // capture released before touching the SDK
        if (was_registered) { ++sdk_stops; return sdk_stop_ok; }
        return true;
      },reason);
    }
  } portal{state};
  portal.start(); portal.start(); CHECK(portal.selects==1);
  portal.stop("Screen share cancelled"); CHECK(state.state()==ShareState::Idle); CHECK(portal.sdk_stops==0);
  portal.start(); portal.format(); portal.send(); CHECK(state.state()==ShareState::Sending);
  portal.stop("PipeWire stream ended",false); CHECK(state.state()==ShareState::Idle); CHECK(portal.sdk_stops==1);
  state.sending(); state.captured(); CHECK(state.state()==ShareState::Idle); // stale callbacks
  portal.start(); portal.format(); portal.stop("SDK failed to start share"); CHECK(state.state()==ShareState::Idle);
  CHECK((states==std::vector<ShareState>{ShareState::PickerOpen,ShareState::Idle,ShareState::PickerOpen,
    ShareState::Capturing,ShareState::Sending,ShareState::Idle,ShareState::PickerOpen,ShareState::Capturing,ShareState::Idle}));
}
static void send_errors() {
  std::string note,error;
  detail::ShareLifecycle state([&](ShareState,const std::string& n,const std::string&) { note=n; });
  detail::ShareSendFailure guard;
  std::function<void()> queued;
  int attempts=0,closes=0,stops=0,errors=0;
  bool stop_ok=true;
  auto send=[&](int result) {
    if (guard.stopped()) return;
    ++attempts;
    guard.observe(result,result==3?"SDKERR_INVALID_PARAMETER":"SDKERR_SUCCESS",3072,1728,[&](const std::string& reason) {
      CHECK(!queued);
      queued=[&,reason] {
        state.finish([&] { ++closes; CHECK(state.state()==ShareState::Sending); },[&] { ++stops; CHECK(closes==stops); return stop_ok; },reason);
        CHECK(state.state()==ShareState::Idle); ++errors; error=reason;
      };
    });
  };
  CHECK(state.begin(false)); state.sending();
  send(3); send(3); send(0); send(3); send(3); CHECK(!queued); // success resets the consecutive counter
  send(3); CHECK(guard.stopped()); CHECK(bool(queued)); CHECK(state.state()==ShareState::Sending);
  send(3); CHECK(attempts==6); // blocked even before worker processes stop
  queued(); queued={}; CHECK(closes==1 && stops==1 && errors==1);
  CHECK(note==error); CHECK(error.find("3072x1728")!=std::string::npos);
  CHECK(error.find("SDKError=3 (SDKERR_INVALID_PARAMETER)")!=std::string::npos);
  CHECK(state.begin(false)); state.sending(); guard={}; stop_ok=false;
  send(3); send(3); send(3); CHECK(bool(queued)); queued(); queued={};
  CHECK(state.state()==ShareState::Idle && errors==2 && stops==2); // SDK stop failure still ends locally
  CHECK(state.begin(false)); // next share can retry
}
int main() { send_errors(); transitions(); portal_cases(); return failures?1:0; }
