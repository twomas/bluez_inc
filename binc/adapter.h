/*
 *   Copyright (c) 2022 Martijn van Welie
 *
 *   Permission is hereby granted, free of charge, to any person obtaining a copy
 *   of this software and associated documentation files (the "Software"), to deal
 *   in the Software without restriction, including without limitation the rights
 *   to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 *   copies of the Software, and to permit persons to whom the Software is
 *   furnished to do so, subject to the following conditions:
 *
 *   The above copyright notice and this permission notice shall be included in all
 *   copies or substantial portions of the Software.
 *
 *   THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 *   IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 *   FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 *   AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 *   LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 *   OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 *   SOFTWARE.
 *
 */

#ifndef BINC_ADAPTER_H
#define BINC_ADAPTER_H

#include <gio/gio.h>
#include "forward_decl.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum DiscoveryState {
    BINC_DISCOVERY_STOPPED = 0, BINC_DISCOVERY_STARTED = 1, BINC_DISCOVERY_STARTING = 2, BINC_DISCOVERY_STOPPING = 3
} DiscoveryState;

typedef void (*AdapterDiscoveryResultCallback)(Adapter *adapter, Device *device);

typedef void (*AdapterDeviceRemovalCallback)(Adapter *adapter, Device *device);

typedef void (*AdapterDiscoveryStateChangeCallback)(Adapter *adapter, DiscoveryState state, const GError *error);

typedef void (*AdapterPoweredStateChangeCallback)(Adapter *adapter, gboolean state);

typedef void (*AdapterAliasChangedCallback)(Adapter *adapter, const char *alias);

typedef void (*RemoteCentralConnectionStateCallback)(Adapter *adapter, Device *device);

typedef void (*AdapterAdvertisingResultCallback)(Adapter *adapter, Advertisement *advertisement,
                                                 const GError *error);

typedef void (*AdapterDeviceDisconnectedCallback)(Adapter *adapter, Device *device, const char *reason,
                                                  const char *message);


Adapter *binc_adapter_get_default(GDBusConnection *dbusConnection);

Adapter *binc_adapter_get(GDBusConnection *dbusConnection, const char *name);

GPtrArray *binc_adapter_find_all(GDBusConnection *dbusConnection);

void binc_adapter_free(Adapter *adapter);

void binc_adapter_start_discovery(Adapter *adapter);

void binc_adapter_stop_discovery(Adapter *adapter);

void binc_adapter_set_discovery_filter(Adapter *adapter, short rssi_threshold, const GPtrArray *service_uuids, const char *pattern);

void binc_adapter_remove_device(Adapter *adapter, Device *device);

/**
 * Like binc_adapter_remove_device, but waits for BlueZ's answer, so the caller knows whether the
 * device (and its bond) is gone. BlueZ reports the removal afterwards, which frees the Device: don't
 * use the Device pointer after this call. Call it from the thread that runs binc's main context.
 *
 * @return TRUE if BlueZ removed the device; FALSE with error set (if not NULL) otherwise
 */
gboolean binc_adapter_remove_device_sync(Adapter *adapter, Device *device, GError **error);

GList *binc_adapter_get_devices(const Adapter *adapter);

/**
 * Re-read this adapter's devices from BlueZ (GetManagedObjects) and bring the device list in line:
 * devices BlueZ has but the list lacks are added, devices the list has but BlueZ no longer has are
 * removed (the device removal callback is called for each, and their Device pointers become invalid),
 * and the properties of the rest are updated. Use it before acting on the whole list, e.g. erasing
 * all bonds, so the result doesn't depend on every InterfacesAdded/Removed signal having arrived.
 *
 * Blocks until BlueZ answers. Call it from the thread that runs binc's main context.
 *
 * @return TRUE if BlueZ answered and the list was refreshed, FALSE otherwise (list left unchanged)
 */
gboolean binc_adapter_refresh_devices(Adapter *adapter);

GList *binc_adapter_get_connected_devices(const Adapter *adapter);

Device *binc_adapter_get_device_by_path(const Adapter *adapter, const char *path); // make this internal

Device *binc_adapter_get_device_by_address(const Adapter *adapter, const char *address);

void binc_adapter_power_on(Adapter *adapter);

void binc_adapter_power_off(Adapter *adapter);

/**
 * Like binc_adapter_power_off, but waits until BlueZ has powered the adapter off. Use it when what
 * comes next depends on the adapter being off, e.g. before freeing the adapter and creating it again:
 * BlueZ reports the change to every D-Bus connection listening at that moment, so an asynchronous
 * power-off can be reported to a connection opened after this one, which then sees a power loss.
 *
 * The powered state callback is called when BlueZ's PropertiesChanged signal arrives, as with
 * binc_adapter_power_off. Blocks the calling thread; call it from the thread that runs binc's main
 * context.
 *
 * @param timeout_msec how long to wait for BlueZ, in milliseconds, or -1 for the D-Bus default (25 s)
 * @return TRUE if the adapter is off; FALSE with error set (if not NULL) otherwise
 */
gboolean binc_adapter_power_off_sync(Adapter *adapter, gint timeout_msec, GError **error);

void binc_adapter_discoverable_on(Adapter *adapter);

void binc_adapter_discoverable_off(Adapter *adapter);

void binc_adapter_pairable_on(Adapter *adapter);

void binc_adapter_pairable_off(Adapter *adapter);

void binc_adapter_connectable_on(Adapter *adapter);

void binc_adapter_connectable_off(Adapter *adapter);

const char *binc_adapter_get_path(const Adapter *adapter);

const char *binc_adapter_get_name(const Adapter *adapter);

const char *binc_adapter_get_alias(const Adapter *adapter);

void binc_adapter_set_alias(Adapter *adapter, const char *alias);

const char *binc_adapter_get_address(const Adapter *adapter);

DiscoveryState binc_adapter_get_discovery_state(const Adapter *adapter);

const char *binc_adapter_get_discovery_state_name(const Adapter *adapter);

gboolean binc_adapter_get_powered_state(const Adapter *adapter);

Advertisement *binc_adapter_get_advertisement(const Adapter *adapter);

void binc_adapter_set_discovery_cb(Adapter *adapter, AdapterDiscoveryResultCallback callback);

void binc_adapter_set_device_removal_cb(Adapter *adapter, AdapterDeviceRemovalCallback callback);

void binc_adapter_set_discovery_state_cb(Adapter *adapter, AdapterDiscoveryStateChangeCallback callback);

void binc_adapter_set_powered_state_cb(Adapter *adapter, AdapterPoweredStateChangeCallback callback);

void binc_adapter_set_alias_changed_cb(Adapter *adapter, AdapterAliasChangedCallback callback);

GDBusConnection *binc_adapter_get_dbus_connection(const Adapter *adapter);

gboolean binc_adapter_is_discoverable(const Adapter *adapter);

gboolean binc_adapter_is_pairable(const Adapter *adapter);

gboolean binc_adapter_is_connectable(const Adapter *adapter);

void binc_adapter_start_advertising(Adapter *adapter, Advertisement *advertisement);

void binc_adapter_stop_advertising(Adapter *adapter, Advertisement *advertisement);

/**
 * Set the callback for the result of binc_adapter_start_advertising()
 *
 * It is called when BlueZ answers RegisterAdvertisement: error is NULL when BlueZ advertises it, otherwise
 * BlueZ's error, and the advertisement is no longer active, so starting it again registers it again.
 * BlueZ can refuse a registration, for example after a controller reset, so use this to retry.
 * error is only valid during the callback. It is not called for a start that does nothing because the
 * advertisement is already active, nor after the adapter is freed.
 *
 * @param adapter the adapter
 * @param callback the callback, or NULL to remove it
 */
void binc_adapter_set_advertising_result_cb(Adapter *adapter, AdapterAdvertisingResultCallback callback);

void binc_adapter_register_application(Adapter *adapter, Application *application);

void binc_adapter_unregister_application(Adapter *adapter, Application *application);

void binc_adapter_set_remote_central_cb(Adapter *adapter, RemoteCentralConnectionStateCallback callback);

/**
 * Set the callback for why a device, central or peripheral, was disconnected
 *
 * It is called for BlueZ's Device1 "Disconnected" signal. Older BlueZ versions don't send that signal, so
 * use the connection state callbacks to track the connection itself. The signal can come before or after
 * the connection state changes.
 *
 * reason is a name such as "org.bluez.Reason.Timeout", "org.bluez.Reason.Local", "org.bluez.Reason.Remote" or
 * "org.bluez.Reason.Authentication"; message is BlueZ's text for it. Both are only valid during the callback.
 *
 * @param adapter the adapter
 * @param callback the callback, or NULL to remove it
 */
void binc_adapter_set_device_disconnected_cb(Adapter *adapter, AdapterDeviceDisconnectedCallback callback);

void binc_adapter_set_user_data(Adapter *adapter, void *user_data);

void *binc_adapter_get_user_data(const Adapter *adapter);

#ifdef __cplusplus
}
#endif

#endif //BINC_ADAPTER_H
