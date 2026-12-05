#include <SDL3/SDL_video.h>
#include <gio/gio.h>
#include <string.h>

#include "platform/native_file_picker.h"

#define PORTAL "org.freedesktop.portal.Desktop"
#define PORTAL_PATH "/org/freedesktop/portal/desktop"
#define REQUEST "org.freedesktop.portal.Request"
#define DBUS "org.freedesktop.DBus"

struct portal_pick {
    GVariant *reply;
    GVariant *response;
    int call_done, service_lost;
};

static void open_finished(GObject *bus, GAsyncResult *result, gpointer data)
{
    struct portal_pick *pick = data;
    pick->reply = g_dbus_connection_call_finish(G_DBUS_CONNECTION(bus), result, NULL);
    pick->call_done = 1;
}

static void response_received(GDBusConnection *bus, const gchar *sender, const gchar *path,
                              const gchar *interface, const gchar *signal, GVariant *response,
                              gpointer data)
{
    struct portal_pick *pick = data;
    if (!pick->response && g_variant_is_of_type(response, G_VARIANT_TYPE("(ua{sv})")))
        pick->response = g_variant_ref(response);
}

static guint subscribe_response(GDBusConnection *bus, const char *path, struct portal_pick *pick)
{
    return g_dbus_connection_signal_subscribe(bus, PORTAL, REQUEST, "Response", path, NULL,
                                              G_DBUS_SIGNAL_FLAGS_NONE, response_received,
                                              pick, NULL);
}

static void portal_owner_changed(GDBusConnection *bus, const gchar *sender, const gchar *path,
                                 const gchar *interface, const gchar *signal, GVariant *change,
                                 gpointer data)
{
    struct portal_pick *pick = data;
    const char *previous;
    g_variant_get_child(change, 1, "&s", &previous);
    if (*previous) pick->service_lost = 1;
}

static GVariant *picker_options(const struct native_file_request *request, const char *token)
{
    GVariantBuilder options;
    g_variant_builder_init(&options, G_VARIANT_TYPE_VARDICT);
    g_variant_builder_add(&options, "{sv}", "handle_token", g_variant_new_string(token));
    g_variant_builder_add(&options, "{sv}", "modal", g_variant_new_boolean(TRUE));
    if (file_picker_chooses_folder(request->kind)) {
        g_variant_builder_add(&options, "{sv}", "directory", g_variant_new_boolean(TRUE));
        g_variant_builder_add(&options, "{sv}", "accept_label", g_variant_new_string("Use Folder"));
    }
    if (request->directory)
        g_variant_builder_add(&options, "{sv}", "current_folder",
                              g_variant_new_bytestring(request->directory));
    if (request->kind == FILE_PICK_CD) {
        GVariantBuilder patterns, filters;
        g_variant_builder_init(&patterns, G_VARIANT_TYPE("a(us)"));
        g_variant_builder_add(&patterns, "(us)", 0u, "*.[iI][sS][oO]");
        g_variant_builder_add(&patterns, "(us)", 0u, "*.[cC][uU][eE]");
        g_variant_builder_init(&filters, G_VARIANT_TYPE("a(sa(us))"));
        g_variant_builder_add(&filters, "(sa(us))", "CD images", &patterns);
        g_variant_builder_add(&options, "{sv}", "filters", g_variant_builder_end(&filters));
    }
    return g_variant_builder_end(&options);
}

static int response_path(const struct native_file_request *request, GVariant *response)
{
    guint32 code;
    g_autoptr(GVariant) values = NULL;
    g_variant_get(response, "(u@a{sv})", &code, &values);
    /* Some backends report Escape or a window close as response 2. */
    if (code != 0) return NATIVE_PICK_CANCELLED;

    g_autoptr(GVariant) uris = g_variant_lookup_value(values, "uris", G_VARIANT_TYPE_STRING_ARRAY);
    if (!uris || g_variant_n_children(uris) != 1) return NATIVE_PICK_INVALID;
    const char *uri;
    g_variant_get_child(uris, 0, "&s", &uri);
    g_autoptr(GFile) file = g_file_new_for_uri(uri);
    g_autofree char *path = g_file_get_path(file);
    return native_file_pick_copy(request, path);
}

int plat_native_file_pick(const struct native_file_request *request)
{
    const SDL_PropertiesID properties = SDL_GetWindowProperties(request->owner);
    if (!properties) return NATIVE_PICK_UNAVAILABLE;
    const Sint64 x11_window = SDL_GetNumberProperty(properties, SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0);
    const char *wayland_handle = SDL_GetStringProperty(
        properties, SDL_PROP_WINDOW_WAYLAND_XDG_TOPLEVEL_EXPORT_HANDLE_STRING, NULL);
    g_autofree char *parent = x11_window > 0 ? g_strdup_printf("x11:%lx", (unsigned long)x11_window)
        : wayland_handle && *wayland_handle ? g_strdup_printf("wayland:%s", wayland_handle)
        : g_strdup("");

    g_autoptr(GDBusConnection) bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL);
    const char *unique_name = bus ? g_dbus_connection_get_unique_name(bus) : NULL;
    if (!unique_name || unique_name[0] != ':') return NATIVE_PICK_UNAVAILABLE;
    g_autofree char *sender = g_strdup(unique_name + 1);
    g_strdelimit(sender, ".", '_');
    g_autofree char *uuid = g_uuid_string_random();
    g_strdelimit(uuid, "-", '_');
    g_autofree char *token = g_strconcat("blink603_", uuid, NULL);
    g_autofree char *path = g_strdup_printf(PORTAL_PATH "/request/%s/%s", sender, token);

    g_autoptr(GMainContext) context = g_main_context_new();
    g_autoptr(GCancellable) call = g_cancellable_new();
    struct portal_pick pick = {0};
    g_main_context_push_thread_default(context);
    const guint owner_subscription = g_dbus_connection_signal_subscribe(
        bus, DBUS, DBUS, "NameOwnerChanged", "/org/freedesktop/DBus", PORTAL,
        G_DBUS_SIGNAL_FLAGS_NONE, portal_owner_changed, &pick, NULL);
    /* A fast backend can send its response before OpenFile returns. */
    guint subscription = subscribe_response(bus, path, &pick);
    g_dbus_connection_call(bus, PORTAL, PORTAL_PATH, "org.freedesktop.portal.FileChooser", "OpenFile",
                           g_variant_new("(ss@a{sv})", parent, request->title,
                                         picker_options(request, token)),
                           G_VARIANT_TYPE("(o)"), G_DBUS_CALL_FLAGS_NONE, 2500, call,
                           open_finished, &pick);

    int interrupted = 0;
    while (!pick.call_done && !interrupted) {
        g_main_context_iteration(context, FALSE);
        if (!pick.call_done) interrupted = request->wait(request->context);
    }
    if (!pick.call_done) {
        g_cancellable_cancel(call);
        while (!pick.call_done) g_main_context_iteration(context, TRUE);
    }

    const char *handle = path;
    if (pick.reply) {
        g_variant_get(pick.reply, "(&o)", &handle);
        if (strcmp(handle, path)) {
            g_clear_pointer(&pick.response, g_variant_unref);
            g_dbus_connection_signal_unsubscribe(bus, subscription);
            subscription = subscribe_response(bus, handle, &pick);
        }
        while (!pick.response && !interrupted && !pick.service_lost &&
               !g_dbus_connection_is_closed(bus)) {
            g_main_context_iteration(context, FALSE);
            if (!pick.response) interrupted = request->wait(request->context);
        }
    }
    if (!pick.response && (interrupted || pick.reply) && !pick.service_lost) {
        /* The owner may be exiting. Let the portal acknowledge the close
         * before the process releases its bus connection. */
        g_autoptr(GVariant) closed = g_dbus_connection_call_sync(
            bus, PORTAL, handle, REQUEST, "Close", NULL, G_VARIANT_TYPE_UNIT,
            G_DBUS_CALL_FLAGS_NO_AUTO_START, 500, NULL, NULL);
    }

    const int result = interrupted ? NATIVE_PICK_INTERRUPTED
        : pick.response ? response_path(request, pick.response) : NATIVE_PICK_UNAVAILABLE;
    g_dbus_connection_signal_unsubscribe(bus, subscription);
    g_dbus_connection_signal_unsubscribe(bus, owner_subscription);
    g_clear_pointer(&pick.reply, g_variant_unref);
    g_clear_pointer(&pick.response, g_variant_unref);
    g_main_context_pop_thread_default(context);
    return result;
}
