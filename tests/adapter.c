/*
 * Tests for the adapter's callback for BlueZ's Device1 "Disconnected" signal.
 * No BlueZ is needed: the test owns org.bluez on a private D-Bus and sends the signals itself.
 */

#include "../binc/adapter.c"

#define ADAPTER_PATH "/org/bluez/hci0"
#define DEV_PATH ADAPTER_PATH "/dev_AA_BB_CC_DD_EE_FF"
#define UNKNOWN_PATH ADAPTER_PATH "/dev_11_22_33_44_55_66"
#define OTHER_ADAPTER_PATH "/org/bluez/hci1/dev_AA_BB_CC_DD_EE_FF"

static GDBusConnection *bluez;  // owns org.bluez
static GDBusConnection *client; // used by binc

static int calls;
static Adapter *last_adapter;
static Device *last_device;
static gchar *last_reason;
static gchar *last_message;

static void on_disconnected(Adapter *adapter, Device *device, const char *reason, const char *message) {
    calls++;
    last_adapter = adapter;
    last_device = device;
    g_free(last_reason);
    last_reason = g_strdup(reason);
    g_free(last_message);
    last_message = g_strdup(message);
}

static GDBusConnection *connect_to(GTestDBus *bus) {
    GError *error = NULL;
    GDBusConnection *connection = g_dbus_connection_new_for_address_sync(
            g_test_dbus_get_bus_address(bus),
            G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT | G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION,
            NULL, NULL, &error);
    g_assert_no_error(error);
    return connection;
}

static void on_marker(GDBusConnection *conn, const gchar *sender, const gchar *path, const gchar *interface,
                      const gchar *signal, GVariant *parameters, gpointer user_data) {
    *(gboolean *) user_data = TRUE;
}

static void emit(const char *path, const char *interface, const char *signal, GVariant *parameters) {
    GError *error = NULL;
    g_dbus_connection_emit_signal(bluez, NULL, path, interface, signal, parameters, &error);
    g_assert_no_error(error);
}

// Wait until the bus has handled everything the client sent, such as its signal subscriptions.
static void sync_client(void) {
    GError *error = NULL;
    GVariant *result = g_dbus_connection_call_sync(client, "org.freedesktop.DBus", "/org/freedesktop/DBus",
                                                   "org.freedesktop.DBus", "GetId", NULL, NULL,
                                                   G_DBUS_CALL_FLAGS_NONE, -1, NULL, &error);
    g_assert_no_error(error);
    g_variant_unref(result);
}

static guint marker_subscription;
static gboolean marker_received;

// Signals from one sender arrive in order: once the marker is here, so is everything sent before it.
static void deliver_signals(void) {
    marker_received = FALSE;
    emit("/test", "test.Marker", "Done", NULL);
    while (!marker_received) g_main_context_iteration(NULL, TRUE);
}

static Adapter *test_adapter(void) {
    calls = 0;
    last_adapter = NULL;
    last_device = NULL;
    g_clear_pointer(&last_reason, g_free);
    g_clear_pointer(&last_message, g_free);

    Adapter *adapter = binc_adapter_create(client, ADAPTER_PATH);
    Device *device = binc_device_create(DEV_PATH, adapter);
    g_hash_table_insert(adapter->devices_cache, g_strdup(DEV_PATH), device);
    sync_client();
    return adapter;
}

static void emit_disconnected(const char *path, const char *reason, const char *message) {
    emit(path, INTERFACE_DEVICE, "Disconnected", g_variant_new("(ss)", reason, message));
}

static void test_reason_is_reported(void) {
    Adapter *adapter = test_adapter();
    binc_adapter_set_device_disconnected_cb(adapter, on_disconnected);

    emit_disconnected(DEV_PATH, "org.bluez.Reason.Authentication", "Authentication failure");
    deliver_signals();

    g_assert_cmpint(calls, ==, 1);
    g_assert_true(last_adapter == adapter);
    g_assert_true(last_device == g_hash_table_lookup(adapter->devices_cache, DEV_PATH));
    g_assert_cmpstr(last_reason, ==, "org.bluez.Reason.Authentication");
    g_assert_cmpstr(last_message, ==, "Authentication failure");

    emit_disconnected(DEV_PATH, "org.bluez.Reason.Timeout", "");
    deliver_signals();
    g_assert_cmpint(calls, ==, 2);
    g_assert_cmpstr(last_reason, ==, "org.bluez.Reason.Timeout");
    g_assert_cmpstr(last_message, ==, "");
    binc_adapter_free(adapter);
}

// A device binc doesn't have, another adapter's device and unexpected arguments are ignored.
static void test_other_signals_are_ignored(void) {
    Adapter *adapter = test_adapter();
    binc_adapter_set_device_disconnected_cb(adapter, on_disconnected);

    emit_disconnected(UNKNOWN_PATH, "org.bluez.Reason.Remote", "");
    emit_disconnected(OTHER_ADAPTER_PATH, "org.bluez.Reason.Remote", "");
    emit(DEV_PATH, INTERFACE_DEVICE, "Disconnected", NULL);
    emit(DEV_PATH, INTERFACE_DEVICE, "Disconnected", g_variant_new("(y)", 3));
    deliver_signals();

    g_assert_cmpint(calls, ==, 0);
    g_assert_cmpuint(g_hash_table_size(adapter->devices_cache), ==, 1);
    binc_adapter_free(adapter);
}

static void test_without_callback(void) {
    Adapter *adapter = test_adapter();
    emit_disconnected(DEV_PATH, "org.bluez.Reason.Local", "");
    deliver_signals();

    binc_adapter_set_device_disconnected_cb(adapter, on_disconnected);
    binc_adapter_set_device_disconnected_cb(adapter, NULL);
    emit_disconnected(DEV_PATH, "org.bluez.Reason.Local", "");
    deliver_signals();
    g_assert_cmpint(calls, ==, 0);
    binc_adapter_free(adapter);
}

// A signal that arrives after the adapter was freed must not reach it.
static void test_signal_after_free(void) {
    Adapter *adapter = test_adapter();
    binc_adapter_set_device_disconnected_cb(adapter, on_disconnected);
    emit_disconnected(DEV_PATH, "org.bluez.Reason.Local", "");
    binc_adapter_free(adapter);
    deliver_signals();
    g_assert_cmpint(calls, ==, 0);
}

int main(int argc, char **argv) {
    g_test_init(&argc, &argv, NULL);
    GTestDBus *bus = g_test_dbus_new(G_TEST_DBUS_NONE);
    g_test_dbus_up(bus);
    bluez = connect_to(bus);
    client = connect_to(bus);

    GError *error = NULL;
    GVariant *owned = g_dbus_connection_call_sync(bluez, "org.freedesktop.DBus", "/org/freedesktop/DBus",
                                                  "org.freedesktop.DBus", "RequestName",
                                                  g_variant_new("(su)", BLUEZ_DBUS, 0), NULL,
                                                  G_DBUS_CALL_FLAGS_NONE, -1, NULL, &error);
    g_assert_no_error(error);
    g_variant_unref(owned);
    marker_subscription = g_dbus_connection_signal_subscribe(client, BLUEZ_DBUS, "test.Marker", "Done", NULL, NULL,
                                                             G_DBUS_SIGNAL_FLAGS_NONE, on_marker, &marker_received,
                                                             NULL);

    g_test_add_func("/adapter/disconnected/reason-is-reported", test_reason_is_reported);
    g_test_add_func("/adapter/disconnected/other-signals-are-ignored", test_other_signals_are_ignored);
    g_test_add_func("/adapter/disconnected/without-callback", test_without_callback);
    g_test_add_func("/adapter/disconnected/signal-after-free", test_signal_after_free);
    int result = g_test_run();

    g_free(last_reason);
    g_free(last_message);
    g_dbus_connection_signal_unsubscribe(client, marker_subscription);
    g_dbus_connection_close_sync(client, NULL, NULL);
    g_object_unref(client);
    g_dbus_connection_close_sync(bluez, NULL, NULL);
    g_object_unref(bluez);
    g_test_dbus_down(bus);
    g_object_unref(bus);
    return result;
}
