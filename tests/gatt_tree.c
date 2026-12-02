/*
 * Tests for how a Device keeps its GATT tree in line with BlueZ's GetManagedObjects reply:
 * the order objects come in, updates in place, removals, and the refresh after a lookup misses.
 * No BlueZ is needed: the replies are built here, on a private D-Bus for the signal subscriptions.
 */

#include "../binc/device.c"

#define DEV_PATH "/org/bluez/hci0/dev_AA_BB_CC_DD_EE_FF"
#define OTHER_PATH "/org/bluez/hci0/dev_11_22_33_44_55_66"
#define SVC1 DEV_PATH "/service0010"
#define SVC2 DEV_PATH "/service0020"
#define CHR1 SVC1 "/char0011"
#define CHR2 SVC1 "/char0014"
#define CHR3 SVC2 "/char0021"
#define DSC1 CHR1 "/desc0013"

#define SVC_UUID "0000180a-0000-1000-8000-00805f9b34fb"
#define SVC2_UUID "0000180f-0000-1000-8000-00805f9b34fb"
#define CHR1_UUID "00002a29-0000-1000-8000-00805f9b34fb"
#define CHR2_UUID "00002a24-0000-1000-8000-00805f9b34fb"
#define CHR3_UUID "00002a19-0000-1000-8000-00805f9b34fb"
#define DSC_UUID "00002902-0000-1000-8000-00805f9b34fb"

static GDBusConnection *test_connection;

static Device *test_device(void) {
    Device *device = g_new0(Device, 1);
    device->path = g_strdup(DEV_PATH);
    device->address = g_strdup("AA:BB:CC:DD:EE:FF");
    device->connection = test_connection;
    device->cancellable = g_cancellable_new();
    device->bondingState = BINC_BOND_NONE;
    device->connection_state = BINC_DISCONNECTED;
    device->mtu = 23;
    return device;
}

// A GetManagedObjects reply, built one object at a time.
typedef struct {
    GVariantBuilder objects;
} Reply;

static void reply_init(Reply *reply) {
    g_variant_builder_init(&reply->objects, G_VARIANT_TYPE("a{oa{sa{sv}}}"));
}

static void reply_add(Reply *reply, const char *path, const char *interface, GVariant *properties) {
    GVariantBuilder ifaces;
    g_variant_builder_init(&ifaces, G_VARIANT_TYPE("a{sa{sv}}"));
    g_variant_builder_add(&ifaces, "{s@a{sv}}", interface, properties);
    g_variant_builder_add(&reply->objects, "{o@a{sa{sv}}}", path, g_variant_builder_end(&ifaces));
}

static GVariant *reply_end(Reply *reply) {
    return g_variant_ref_sink(g_variant_new("(@a{oa{sa{sv}}})", g_variant_builder_end(&reply->objects)));
}

static void add_service(Reply *reply, const char *path, const char *uuid) {
    GVariantBuilder props;
    g_variant_builder_init(&props, G_VARIANT_TYPE_VARDICT);
    g_variant_builder_add(&props, "{sv}", "UUID", g_variant_new_string(uuid));
    g_variant_builder_add(&props, "{sv}", "Primary", g_variant_new_boolean(TRUE));
    reply_add(reply, path, INTERFACE_SERVICE, g_variant_builder_end(&props));
}

static void add_characteristic(Reply *reply, const char *path, const char *uuid, const char *service,
                               const char *const *flags, gboolean notifying) {
    GVariantBuilder props;
    g_variant_builder_init(&props, G_VARIANT_TYPE_VARDICT);
    g_variant_builder_add(&props, "{sv}", "UUID", g_variant_new_string(uuid));
    g_variant_builder_add(&props, "{sv}", "Service", g_variant_new_object_path(service));
    g_variant_builder_add(&props, "{sv}", "Flags", g_variant_new_strv(flags, -1));
    g_variant_builder_add(&props, "{sv}", "Notifying", g_variant_new_boolean(notifying));
    reply_add(reply, path, INTERFACE_CHARACTERISTIC, g_variant_builder_end(&props));
}

static void add_descriptor(Reply *reply, const char *path, const char *uuid, const char *characteristic) {
    static const char *const flags[] = {"read", "write", NULL};
    GVariantBuilder props;
    g_variant_builder_init(&props, G_VARIANT_TYPE_VARDICT);
    g_variant_builder_add(&props, "{sv}", "UUID", g_variant_new_string(uuid));
    g_variant_builder_add(&props, "{sv}", "Characteristic", g_variant_new_object_path(characteristic));
    g_variant_builder_add(&props, "{sv}", "Flags", g_variant_new_strv(flags, -1));
    reply_add(reply, path, INTERFACE_DESCRIPTOR, g_variant_builder_end(&props));
}

static const char *const READ_NOTIFY[] = {"read", "notify", NULL};
static const char *const WRITE[] = {"write", "write-without-response", NULL};
static const char *const READ[] = {"read", NULL};

// The full tree: two services, three characteristics, one descriptor. children_first lists every
// object before its parent, which BlueZ doesn't promise not to do.
static GVariant *full_tree(gboolean children_first) {
    Reply reply;
    reply_init(&reply);
    if (children_first) {
        add_descriptor(&reply, DSC1, DSC_UUID, CHR1);
        add_characteristic(&reply, CHR3, CHR3_UUID, SVC2, READ, FALSE);
        add_characteristic(&reply, CHR2, CHR2_UUID, SVC1, WRITE, FALSE);
        add_characteristic(&reply, CHR1, CHR1_UUID, SVC1, READ_NOTIFY, FALSE);
        add_service(&reply, SVC2, SVC2_UUID);
        add_service(&reply, SVC1, SVC_UUID);
    } else {
        add_service(&reply, SVC1, SVC_UUID);
        add_characteristic(&reply, CHR1, CHR1_UUID, SVC1, READ_NOTIFY, FALSE);
        add_descriptor(&reply, DSC1, DSC_UUID, CHR1);
        add_characteristic(&reply, CHR2, CHR2_UUID, SVC1, WRITE, FALSE);
        add_service(&reply, SVC2, SVC2_UUID);
        add_characteristic(&reply, CHR3, CHR3_UUID, SVC2, READ, FALSE);
    }
    return reply_end(&reply);
}

static void merge(Device *device, GVariant *reply) {
    binc_internal_merge_gatt_tree(device, reply);
    g_variant_unref(reply);
}

static void assert_full_tree(Device *device) {
    g_assert_cmpuint(g_list_length(binc_device_get_services(device)), ==, 2);
    g_assert_cmpuint(g_hash_table_size(device->characteristics), ==, 3);
    g_assert_cmpuint(g_hash_table_size(device->descriptors), ==, 1);

    Service *service = binc_device_get_service(device, SVC_UUID);
    g_assert_nonnull(service);
    g_assert_cmpuint(g_list_length(binc_service_get_characteristics(service)), ==, 2);

    Characteristic *chr1 = binc_device_get_characteristic(device, SVC_UUID, CHR1_UUID);
    g_assert_nonnull(chr1);
    g_assert_true(binc_characteristic_get_service(chr1) == service);
    g_assert_true(binc_characteristic_supports_notify(chr1));
    Descriptor *descriptor = binc_characteristic_get_descriptor(chr1, DSC_UUID);
    g_assert_nonnull(descriptor);
    g_assert_true(binc_descriptor_get_char(descriptor) == chr1);

    g_assert_nonnull(binc_device_get_characteristic(device, SVC_UUID, CHR2_UUID));
    g_assert_nonnull(binc_device_get_characteristic(device, SVC2_UUID, CHR3_UUID));
}

static void test_parents_first(void) {
    Device *device = test_device();
    merge(device, full_tree(FALSE));
    assert_full_tree(device);
    binc_device_free(device);
}

// Every object listed before its parent: nothing may be dropped (or leaked).
static void test_children_first(void) {
    Device *device = test_device();
    merge(device, full_tree(TRUE));
    assert_full_tree(device);
    binc_device_free(device);
}

// Reading the same tree again keeps every object, so pointers held by callers stay valid, and
// properties that changed are updated.
static void test_update_in_place(void) {
    Device *device = test_device();
    merge(device, full_tree(FALSE));
    Service *service = binc_device_get_service(device, SVC_UUID);
    Characteristic *chr1 = binc_device_get_characteristic(device, SVC_UUID, CHR1_UUID);
    Characteristic *chr2 = binc_device_get_characteristic(device, SVC_UUID, CHR2_UUID);
    Descriptor *descriptor = binc_characteristic_get_descriptor(chr1, DSC_UUID);
    g_assert_false(binc_characteristic_is_notifying(chr1));

    Reply reply;
    reply_init(&reply);
    add_service(&reply, SVC1, SVC_UUID);
    add_characteristic(&reply, CHR1, CHR1_UUID, SVC1, READ_NOTIFY, TRUE); // now notifying
    add_descriptor(&reply, DSC1, DSC_UUID, CHR1);
    add_characteristic(&reply, CHR2, CHR2_UUID, SVC1, READ, FALSE); // flags changed
    add_service(&reply, SVC2, SVC2_UUID);
    add_characteristic(&reply, CHR3, CHR3_UUID, SVC2, READ, FALSE);
    merge(device, reply_end(&reply));

    assert_full_tree(device);
    g_assert_true(binc_device_get_service(device, SVC_UUID) == service);
    g_assert_true(binc_device_get_characteristic(device, SVC_UUID, CHR1_UUID) == chr1);
    g_assert_true(binc_device_get_characteristic(device, SVC_UUID, CHR2_UUID) == chr2);
    g_assert_true(binc_characteristic_get_descriptor(chr1, DSC_UUID) == descriptor);
    g_assert_true(binc_characteristic_is_notifying(chr1));
    g_assert_true(binc_characteristic_supports_read(chr2));
    g_assert_false(binc_characteristic_supports_write(chr2, WITH_RESPONSE));
    // Each characteristic is linked to its service once, however often the tree is read.
    g_assert_cmpuint(g_list_length(binc_service_get_characteristics(service)), ==, 2);
    binc_device_free(device);
}

// Objects BlueZ no longer has are dropped and unlinked from their parents; the rest stay.
static void test_removed_objects(void) {
    Device *device = test_device();
    merge(device, full_tree(FALSE));
    Characteristic *chr2 = binc_device_get_characteristic(device, SVC_UUID, CHR2_UUID);

    // CHR1 with its descriptor and all of SVC2 are gone.
    Reply reply;
    reply_init(&reply);
    add_service(&reply, SVC1, SVC_UUID);
    add_characteristic(&reply, CHR2, CHR2_UUID, SVC1, WRITE, FALSE);
    merge(device, reply_end(&reply));

    g_assert_cmpuint(g_list_length(binc_device_get_services(device)), ==, 1);
    g_assert_null(binc_device_get_service(device, SVC2_UUID));
    g_assert_cmpuint(g_hash_table_size(device->characteristics), ==, 1);
    g_assert_cmpuint(g_hash_table_size(device->descriptors), ==, 0);
    g_assert_null(binc_device_get_characteristic(device, SVC_UUID, CHR1_UUID));
    Service *service = binc_device_get_service(device, SVC_UUID);
    g_assert_cmpuint(g_list_length(binc_service_get_characteristics(service)), ==, 1);
    g_assert_true(binc_device_get_characteristic(device, SVC_UUID, CHR2_UUID) == chr2);

    // And they come back when BlueZ has them again.
    merge(device, full_tree(TRUE));
    assert_full_tree(device);
    binc_device_free(device);
}

// Another device's objects, and a characteristic whose service BlueZ didn't list, are left out.
static void test_foreign_and_orphan_objects(void) {
    Device *device = test_device();
    Reply reply;
    reply_init(&reply);
    add_service(&reply, SVC1, SVC_UUID);
    add_characteristic(&reply, CHR1, CHR1_UUID, SVC1, READ_NOTIFY, FALSE);
    add_service(&reply, OTHER_PATH "/service0010", SVC2_UUID);
    add_characteristic(&reply, OTHER_PATH "/service0010/char0011", CHR3_UUID, OTHER_PATH "/service0010", READ,
                       FALSE);
    // A path that only starts like ours: dev_AA_BB_CC_DD_EE_FF0 is not dev_AA_BB_CC_DD_EE_FF.
    add_service(&reply, DEV_PATH "0/service0010", SVC2_UUID);
    // Its service is missing from the reply.
    add_characteristic(&reply, SVC2 "/char0030", CHR2_UUID, SVC2, READ, FALSE);
    merge(device, reply_end(&reply));

    g_assert_cmpuint(g_list_length(binc_device_get_services(device)), ==, 1);
    g_assert_cmpuint(g_hash_table_size(device->characteristics), ==, 1);
    g_assert_nonnull(binc_device_get_characteristic(device, SVC_UUID, CHR1_UUID));
    binc_device_free(device);
}

// A lookup that misses reads the tree again only while connected with services resolved, and at
// most once a second.
static void test_refresh_after_miss_conditions(void) {
    Device *device = test_device();

    g_assert_false(binc_internal_refresh_after_miss(device, CHR1_UUID));
    g_assert_cmpint(device->last_gatt_refresh, ==, 0);

    device->connection_state = BINC_CONNECTED;
    g_assert_false(binc_internal_refresh_after_miss(device, CHR1_UUID));
    g_assert_cmpint(device->last_gatt_refresh, ==, 0);

    device->services_resolved = TRUE;
    // There is no BlueZ on the test bus, so the refresh itself fails, but it was tried.
    g_assert_false(binc_internal_refresh_after_miss(device, CHR1_UUID));
    const gint64 tried = device->last_gatt_refresh;
    g_assert_cmpint(tried, !=, 0);

    // Within the second: not tried again.
    g_assert_false(binc_internal_refresh_after_miss(device, CHR1_UUID));
    g_assert_cmpint(device->last_gatt_refresh, ==, tried);

    // Once the second has passed it is.
    device->last_gatt_refresh -= GATT_REFRESH_MIN_INTERVAL_US;
    g_assert_false(binc_internal_refresh_after_miss(device, CHR1_UUID));
    g_assert_cmpint(device->last_gatt_refresh, >, tried - GATT_REFRESH_MIN_INTERVAL_US);
    binc_device_free(device);
}

// The services resolved while bonding were noted; the tree is read once bonding is over.
static void test_tree_pending_while_bonding(void) {
    Device *device = test_device();
    device->services_resolved = TRUE;
    device->gatt_tree_pending = TRUE;
    device->bondingState = BINC_BONDING;

    binc_internal_collect_gatt_tree_if_pending(device);
    g_assert_true(device->gatt_tree_pending);
    g_assert_false(device->service_discovery_started);

    device->bondingState = BINC_BONDED;
    binc_internal_collect_gatt_tree_if_pending(device);
    g_assert_false(device->gatt_tree_pending);
    g_assert_true(device->service_discovery_started);

    // The GetManagedObjects call it started fails on the test bus; let it finish before freeing.
    for (int i = 0; i < 50 && g_main_context_iteration(NULL, FALSE); i++) {}
    binc_device_free(device);
}

// ---------------------------------------------------------------------------------------
// Bonding that ends without BlueZ changing Paired or Bonded

static int bonding_calls;
static BondingState bonding_new, bonding_old;
static gchar *bonding_error;

static void on_bonding_state(Device *device, BondingState new_state, BondingState old_state, const GError *error) {
    bonding_calls++;
    bonding_new = new_state;
    bonding_old = old_state;
    g_free(bonding_error);
    bonding_error = error != NULL ? g_strdup(error->message) : NULL;
}

static Device *bonding_device(void) {
    bonding_calls = 0;
    g_clear_pointer(&bonding_error, g_free);
    Device *device = test_device();
    binc_device_set_bonding_state_changed_cb(device, on_bonding_state);
    device->connection_state = BINC_CONNECTED;
    device->bondingState = BINC_BONDING; // as the agent leaves it
    return device;
}

// Let a GetManagedObjects started on the test bus (which has no BlueZ) fail before freeing.
static void finish_pending_calls(void) {
    for (int i = 0; i < 50 && g_main_context_iteration(NULL, FALSE); i++) {}
}

// Pair failed: the state goes back to what BlueZ last reported, the callback gets the error, and
// the GATT tree that waited for the bonding is read.
static void test_bonding_ended_by_failed_pair(void) {
    Device *device = bonding_device();
    device->services_resolved = TRUE;
    device->gatt_tree_pending = TRUE;

    GError *error = g_error_new_literal(G_IO_ERROR, G_IO_ERROR_FAILED, "Authentication Failed");
    binc_internal_device_bonding_ended(device, error);
    g_error_free(error);

    g_assert_cmpint(device->bondingState, ==, BINC_BOND_NONE);
    g_assert_cmpint(bonding_calls, ==, 1);
    g_assert_cmpint(bonding_new, ==, BINC_BOND_NONE);
    g_assert_cmpint(bonding_old, ==, BINC_BONDING);
    g_assert_cmpstr(bonding_error, ==, "Authentication Failed");
    g_assert_false(device->gatt_tree_pending);
    g_assert_true(device->service_discovery_started);

    finish_pending_calls();
    binc_device_free(device);
}

// A device that was already bonded stays bonded when a new bonding attempt fails.
static void test_bonding_ended_keeps_an_existing_bond(void) {
    Device *device = bonding_device();
    device->bonded = TRUE;
    device->bonded_known = TRUE;

    binc_internal_device_bonding_ended(device, NULL);
    g_assert_cmpint(device->bondingState, ==, BINC_BONDED);
    g_assert_cmpint(bonding_calls, ==, 1);
    g_assert_null(bonding_error);
    g_assert_false(device->service_discovery_started); // nothing was waiting
    binc_device_free(device);
}

// Not bonding: nothing changes, no callback.
static void test_bonding_ended_when_not_bonding(void) {
    Device *device = bonding_device();
    device->bondingState = BINC_BOND_NONE;
    binc_internal_device_bonding_ended(device, NULL);
    g_assert_cmpint(bonding_calls, ==, 0);
    binc_device_free(device);
}

// The link dropped while bonding: bonding is over, and there is no tree left to wait for.
static void test_bonding_ended_by_disconnect(void) {
    Device *device = bonding_device();
    device->services_resolved = TRUE;
    device->gatt_tree_pending = TRUE;
    subscribe_prop_changed(device);

    GVariantBuilder props;
    g_variant_builder_init(&props, G_VARIANT_TYPE_VARDICT);
    g_variant_builder_add(&props, "{sv}", "Connected", g_variant_new_boolean(FALSE));
    GVariant *params = g_variant_ref_sink(g_variant_new("(s@a{sv}@as)", "org.bluez.Device1",
                                                        g_variant_builder_end(&props),
                                                        g_variant_new_strv(NULL, 0)));
    binc_device_changed(NULL, NULL, NULL, NULL, NULL, params, device);
    g_variant_unref(params);

    g_assert_cmpint(device->connection_state, ==, BINC_DISCONNECTED);
    g_assert_cmpint(device->bondingState, ==, BINC_BOND_NONE);
    g_assert_cmpint(bonding_calls, ==, 1);
    g_assert_false(device->gatt_tree_pending);
    g_assert_false(device->service_discovery_started);
    binc_device_free(device);
}

int main(int argc, char **argv) {
    g_test_init(&argc, &argv, NULL);
    GTestDBus *bus = g_test_dbus_new(G_TEST_DBUS_NONE);
    g_test_dbus_up(bus);
    GError *error = NULL;
    test_connection = g_dbus_connection_new_for_address_sync(
            g_test_dbus_get_bus_address(bus),
            G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT | G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION,
            NULL, NULL, &error);
    g_assert_no_error(error);

    g_test_add_func("/device/gatt-tree/parents-first", test_parents_first);
    g_test_add_func("/device/gatt-tree/children-first", test_children_first);
    g_test_add_func("/device/gatt-tree/update-in-place", test_update_in_place);
    g_test_add_func("/device/gatt-tree/removed-objects", test_removed_objects);
    g_test_add_func("/device/gatt-tree/foreign-and-orphan", test_foreign_and_orphan_objects);
    g_test_add_func("/device/gatt-tree/refresh-after-miss", test_refresh_after_miss_conditions);
    g_test_add_func("/device/gatt-tree/pending-while-bonding", test_tree_pending_while_bonding);
    g_test_add_func("/device/bonding/ended-by-failed-pair", test_bonding_ended_by_failed_pair);
    g_test_add_func("/device/bonding/keeps-an-existing-bond", test_bonding_ended_keeps_an_existing_bond);
    g_test_add_func("/device/bonding/ended-when-not-bonding", test_bonding_ended_when_not_bonding);
    g_test_add_func("/device/bonding/ended-by-disconnect", test_bonding_ended_by_disconnect);
    int result = g_test_run();
    g_free(bonding_error);

    g_dbus_connection_close_sync(test_connection, NULL, &error);
    g_assert_no_error(error);
    g_object_unref(test_connection);
    g_test_dbus_down(bus);
    g_object_unref(bus);
    return result;
}
