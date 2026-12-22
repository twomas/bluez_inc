/*
 * Tests for the adapter's callback for the result of binc_adapter_start_advertising().
 * No BlueZ is needed: the test owns org.bluez on a private D-Bus and answers RegisterAdvertisement itself.
 */

#include "../binc/adapter.c"

#define ADAPTER_PATH "/org/bluez/hci0"

static GDBusConnection *bluez;  // owns org.bluez
static GDBusConnection *client; // used by binc

static const char manager_xml[] =
        "<node>"
        "  <interface name='org.bluez.LEAdvertisingManager1'>"
        "    <method name='RegisterAdvertisement'>"
        "      <arg name='advertisement' type='o' direction='in'/>"
        "      <arg name='options' type='a{sv}' direction='in'/>"
        "    </method>"
        "    <method name='UnregisterAdvertisement'>"
        "      <arg name='advertisement' type='o' direction='in'/>"
        "    </method>"
        "  </interface>"
        "</node>";

static int registers;            // RegisterAdvertisement calls the fake BlueZ answered
static gboolean refuse_register; // answer them with org.bluez.Error.Failed
static int refuse_first;         // also refuse this many first calls

static int calls;
static Adapter *last_adapter;
static Advertisement *last_advertisement;
static gchar *last_error; // the D-Bus error name, or NULL for success

static void on_method(GDBusConnection *connection, const gchar *sender, const gchar *path,
                      const gchar *interface, const gchar *method, GVariant *parameters,
                      GDBusMethodInvocation *invocation, gpointer user_data) {
    if (g_str_equal(method, "RegisterAdvertisement")) {
        registers++;
        if (refuse_register || registers <= refuse_first) {
            g_dbus_method_invocation_return_dbus_error(invocation, "org.bluez.Error.Failed", "Failed");
            return;
        }
    }
    g_dbus_method_invocation_return_value(invocation, NULL);
}

static const GDBusInterfaceVTable manager_vtable = {on_method, NULL, NULL, {0}};

static void on_result(Adapter *adapter, Advertisement *advertisement, const GError *error) {
    calls++;
    last_adapter = adapter;
    last_advertisement = advertisement;
    g_clear_pointer(&last_error, g_free);
    if (error != NULL) {
        last_error = g_dbus_error_get_remote_error(error);
        g_assert_nonnull(last_error);
    }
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

// Iterate until the callback has run `count` times in total.
static void wait_for_calls(int count) {
    while (calls < count) g_main_context_iteration(NULL, TRUE);
}

static void on_ping(GObject *source, GAsyncResult *result, gpointer user_data) {
    GError *error = NULL;
    GVariant *reply = g_dbus_connection_call_finish(G_DBUS_CONNECTION(source), result, &error);
    g_assert_no_error(error);
    g_variant_unref(reply);
    *(gboolean *) user_data = TRUE;
}

// Iterate until the fake BlueZ has answered `count` RegisterAdvertisement calls and binc has handled the replies:
// replies from one sender arrive in order, so once the ping's reply is handled, so are those before it.
static void wait_for_registers(int count) {
    while (registers < count) g_main_context_iteration(NULL, TRUE);
    gboolean pinged = FALSE;
    g_dbus_connection_call(client, BLUEZ_DBUS, "/", "org.freedesktop.DBus.Peer", "Ping", NULL, NULL,
                           G_DBUS_CALL_FLAGS_NONE, -1, NULL, on_ping, &pinged);
    while (!pinged) g_main_context_iteration(NULL, TRUE);
}

static Adapter *test_adapter(void) {
    calls = 0;
    registers = 0;
    refuse_register = FALSE;
    refuse_first = 0;
    last_adapter = NULL;
    last_advertisement = NULL;
    g_clear_pointer(&last_error, g_free);
    return binc_adapter_create(client, ADAPTER_PATH);
}

static void test_success_is_reported(void) {
    Adapter *adapter = test_adapter();
    binc_adapter_set_advertising_result_cb(adapter, on_result);
    Advertisement *advertisement = binc_advertisement_create();

    binc_adapter_start_advertising(adapter, advertisement);
    wait_for_calls(1);

    g_assert_cmpint(calls, ==, 1);
    g_assert_cmpint(registers, ==, 1);
    g_assert_true(last_adapter == adapter);
    g_assert_true(last_advertisement == advertisement);
    g_assert_null(last_error);
    g_assert_true(binc_advertisement_is_active(advertisement));

    binc_adapter_stop_advertising(adapter, advertisement);
    binc_adapter_free(adapter);
    binc_advertisement_free(advertisement);
}

// A refused registration is reported, leaves the advertisement inactive, and starting it again registers it again.
static void test_failure_is_reported_and_retry_registers_again(void) {
    Adapter *adapter = test_adapter();
    binc_adapter_set_advertising_result_cb(adapter, on_result);
    Advertisement *advertisement = binc_advertisement_create();

    refuse_register = TRUE;
    binc_adapter_start_advertising(adapter, advertisement);
    wait_for_calls(1);

    g_assert_cmpint(registers, ==, 1);
    g_assert_true(last_advertisement == advertisement);
    g_assert_cmpstr(last_error, ==, "org.bluez.Error.Failed");
    g_assert_false(binc_advertisement_is_active(advertisement));

    refuse_register = FALSE;
    binc_adapter_start_advertising(adapter, advertisement);
    wait_for_calls(2);

    g_assert_cmpint(registers, ==, 2);
    g_assert_null(last_error);
    g_assert_true(binc_advertisement_is_active(advertisement));

    binc_adapter_stop_advertising(adapter, advertisement);
    binc_adapter_free(adapter);
    binc_advertisement_free(advertisement);
}

// A start for an advertisement that is already active sends nothing, so there is no result to report.
static void test_start_while_active_reports_nothing(void) {
    Adapter *adapter = test_adapter();
    binc_adapter_set_advertising_result_cb(adapter, on_result);
    Advertisement *advertisement = binc_advertisement_create();

    binc_adapter_start_advertising(adapter, advertisement);
    wait_for_calls(1);
    binc_adapter_start_advertising(adapter, advertisement);
    wait_for_registers(1);

    g_assert_cmpint(calls, ==, 1);
    g_assert_cmpint(registers, ==, 1);

    binc_adapter_stop_advertising(adapter, advertisement);
    binc_adapter_free(adapter);
    binc_advertisement_free(advertisement);
}

static void test_without_callback(void) {
    Adapter *adapter = test_adapter();
    binc_adapter_set_advertising_result_cb(adapter, on_result);
    binc_adapter_set_advertising_result_cb(adapter, NULL);
    Advertisement *advertisement = binc_advertisement_create();

    refuse_register = TRUE;
    binc_adapter_start_advertising(adapter, advertisement);
    wait_for_registers(1);

    g_assert_cmpint(calls, ==, 0);
    g_assert_false(binc_advertisement_is_active(advertisement));

    binc_adapter_free(adapter);
    binc_advertisement_free(advertisement);
}

// A reply to a start that was stopped before BlueZ answered is not reported, and doesn't touch the
// advertisement, which the application may have freed: here a refused first start, stopped and started
// again (as when the contents change), must not mark the second, accepted start inactive.
static void test_reply_after_stop_is_ignored(void) {
    Adapter *adapter = test_adapter();
    binc_adapter_set_advertising_result_cb(adapter, on_result);
    Advertisement *advertisement = binc_advertisement_create();

    refuse_first = 1;
    binc_adapter_start_advertising(adapter, advertisement);
    binc_adapter_stop_advertising(adapter, advertisement);
    binc_adapter_start_advertising(adapter, advertisement);
    wait_for_calls(1);
    wait_for_registers(2);

    g_assert_cmpint(calls, ==, 1);
    g_assert_null(last_error);
    g_assert_true(binc_advertisement_is_active(advertisement));

    // Stopped and freed while pending: the reply must not reach the freed advertisement (ASan checks this)
    binc_adapter_stop_advertising(adapter, advertisement);
    binc_adapter_start_advertising(adapter, advertisement);
    binc_adapter_stop_advertising(adapter, advertisement);
    binc_advertisement_free(advertisement);
    wait_for_registers(3);
    g_assert_cmpint(calls, ==, 1);

    binc_adapter_free(adapter);
}

// A reply that arrives after the adapter was freed must not reach it.
static void test_reply_after_free(void) {
    Adapter *adapter = test_adapter();
    binc_adapter_set_advertising_result_cb(adapter, on_result);
    Advertisement *advertisement = binc_advertisement_create();

    binc_adapter_start_advertising(adapter, advertisement);
    binc_adapter_free(adapter);
    wait_for_registers(1);

    g_assert_cmpint(calls, ==, 0);
    binc_advertisement_free(advertisement);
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

    GDBusNodeInfo *node = g_dbus_node_info_new_for_xml(manager_xml, &error);
    g_assert_no_error(error);
    guint registration = g_dbus_connection_register_object(bluez, ADAPTER_PATH, node->interfaces[0],
                                                           &manager_vtable, NULL, NULL, &error);
    g_assert_no_error(error);

    g_test_add_func("/adapter/advertising-result/success-is-reported", test_success_is_reported);
    g_test_add_func("/adapter/advertising-result/failure-is-reported-and-retry-registers-again",
                    test_failure_is_reported_and_retry_registers_again);
    g_test_add_func("/adapter/advertising-result/start-while-active-reports-nothing",
                    test_start_while_active_reports_nothing);
    g_test_add_func("/adapter/advertising-result/without-callback", test_without_callback);
    g_test_add_func("/adapter/advertising-result/reply-after-stop-is-ignored", test_reply_after_stop_is_ignored);
    g_test_add_func("/adapter/advertising-result/reply-after-free", test_reply_after_free);
    int result = g_test_run();

    g_free(last_error);
    g_dbus_connection_unregister_object(bluez, registration);
    g_dbus_node_info_unref(node);
    g_object_unref(client);
    g_object_unref(bluez);
    g_test_dbus_down(bus);
    g_object_unref(bus);
    return result;
}
