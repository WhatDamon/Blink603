typedef struct {
    host_connection_form fields;
    plat_net_forward rules[PLAT_NET_MAX_FORWARDS];
} connection_settings;

static unsigned connection_port(const char *value)
{
    if (!*value || value[strspn(value, "0123456789")]) return 0;
    const unsigned long port = strtoul(value, NULL, 10);
    return port <= UINT16_MAX ? (unsigned)port : 0;
}

static void connection_select_rule(connection_settings *edit, unsigned index)
{
    host_connection_form *fields = &edit->fields;
    const plat_net_forward *rule = &edit->rules[index];
    fields->index = index;
    fields->type = rule->udp != 0;
    snprintf(fields->address, sizeof fields->address, "%s", rule->address);
    fields->port[0] = fields->guest[0] = 0;
    if (rule->host_port) snprintf(fields->port, sizeof fields->port, "%hu", (unsigned short)rule->host_port);
    if (rule->guest_port) snprintf(fields->guest, sizeof fields->guest, "%hu", (unsigned short)rule->guest_port);
}

static const char *connection_store_rule(connection_settings *edit)
{
    host_connection_form *fields = &edit->fields;
    if (!fields->count) return NULL;
    const unsigned host = connection_port(fields->port), guest = connection_port(fields->guest);
    struct in_addr address;
    if (*fields->address && inet_pton(AF_INET, fields->address, &address) != 1)
        return "Enter a valid IPv4 bind address.";
    if (!host) return "Enter a host port from 1 through 65535.";
    if (!guest) return "Enter a guest port from 1 through 65535.";
    plat_net_forward *rule = &edit->rules[fields->index];
    *rule = (plat_net_forward){.host_port = host, .guest_port = guest, .udp = fields->type != 0};
    snprintf(rule->address, sizeof rule->address, "%s", fields->address);
    return NULL;
}

static const char *connection_change_rule(connection_settings *edit, int choice)
{
    host_connection_form *fields = &edit->fields;
    if (choice == 3) {
        if (!fields->count) return NULL;
        const unsigned index = fields->index;
        --fields->count;
        memmove(edit->rules + index, edit->rules + index + 1,
                (fields->count - index) * sizeof edit->rules[0]);
        if (fields->count)
            connection_select_rule(edit, index < fields->count ? index : fields->count - 1);
        return NULL;
    }
    if (choice == 2 && fields->count == PLAT_NET_MAX_FORWARDS) return "The rule list is full.";
    if (choice != 2 && !fields->count) return NULL;
    if ((choice == 0 && fields->index == 0) ||
        (choice == 1 && fields->index + 1 == fields->count)) return NULL;
    const char *error = connection_store_rule(edit);
    if (error) return error;
    if (choice == 2) {
        const unsigned index = fields->count++;
        edit->rules[index] = (plat_net_forward){0};
        connection_select_rule(edit, index);
    } else {
        connection_select_rule(edit, choice == 0 ? fields->index - 1 : fields->index + 1);
    }
    return NULL;
}

static const char *connection_open(connection_settings *edit, const bebox_hardware_settings *settings,
                                   host_hardware_page page, unsigned index)
{
    *edit = (connection_settings){0};
    if (page == HOST_HARDWARE_FORWARD_FORM) {
        const int count = plat_net_nat_read_forwards(settings->netforward, edit->rules);
        if (count < 0) return "Saved rules are invalid. Add replacement rules or cancel.";
        edit->fields.count = (unsigned)count;
        if (count) connection_select_rule(edit, 0);
        return NULL;
    }
    edit->fields.index = index;
    plat_serial_fields fields;
    if (plat_serial_read_fields(settings->serial_port[index], &fields) != 0)
        return "Saved backend is invalid. Choose a backend or cancel.";
    edit->fields.type = fields.mode;
    snprintf(edit->fields.path, sizeof edit->fields.path, "%s", fields.path);
    snprintf(edit->fields.address, sizeof edit->fields.address, "%s", fields.address);
    if (fields.port) snprintf(edit->fields.port, sizeof edit->fields.port, "%hu", (unsigned short)fields.port);
    return NULL;
}

static const char *connection_save(connection_settings *edit, bebox_hardware_settings *settings,
                                   host_hardware_page page)
{
    host_connection_form *fields = &edit->fields;
    if (page == HOST_HARDWARE_FORWARD_FORM) {
        const char *error = connection_store_rule(edit);
        if (error) return error;
        char serialized[sizeof settings->netforward];
        if (plat_net_nat_write_forwards(serialized, sizeof serialized, edit->rules, fields->count) != 0) {
            char current[PLAT_NET_MAX_FORWARDS * 40];
            for (unsigned i = 1; i <= fields->count; ++i) {
                if (plat_net_nat_write_forwards(current, sizeof current, edit->rules, i) != 0) {
                    connection_select_rule(edit, i - 1);
                    return "This rule conflicts with an earlier host address and port.";
                }
            }
            return "Too many rules for this instance configuration.";
        }
        strcpy(settings->netforward, serialized);
        return NULL;
    }
    plat_serial_fields serial = {.mode = (plat_serial_mode)fields->type, .port = connection_port(fields->port)};
    snprintf(serial.path, sizeof serial.path, "%s", fields->path);
    snprintf(serial.address, sizeof serial.address, "%s", *fields->address ? fields->address : "127.0.0.1");
    if ((serial.mode == PLAT_SERIAL_FILE || serial.mode == PLAT_SERIAL_DEVICE) && !*serial.path)
        return "Enter the file or device path.";
    if (serial.mode >= PLAT_SERIAL_TCP_LISTEN) {
        struct in_addr address;
        if (inet_pton(AF_INET, serial.address, &address) != 1) return "Enter a valid IPv4 address.";
        if (!serial.port) return "Enter a TCP port from 1 through 65535.";
    }
    char spec[sizeof settings->serial_port[0]];
    if (plat_serial_write_fields(spec, sizeof spec, &serial) != 0) return "The serial configuration cannot be saved.";
    strcpy(settings->serial_port[fields->index], spec);
    return NULL;
}

static int settings_row_available(const bebox_hardware_settings *settings, const connection_settings *edit,
                                  host_hardware_page page, unsigned row, host_settings_mode mode, int pending)
{
    if (row >= host_hardware_rows(page)) return 1;
    if (!host_hardware_row_enabled(page, row, settings->hobbit) ||
        !host_hardware_row_visible(page, row, mode, pending)) return 0;
    if (page == HOST_HARDWARE_CONNECTIONS) {
        if (row == HOST_NET_ENDPOINT) return settings->net && !settings->nat;
        if (row == HOST_NET_FORWARDS) return settings->nat;
    }
    if (page == HOST_HARDWARE_FORWARD_FORM) return row == 0 || edit->fields.count;
    if (page == HOST_HARDWARE_SERIAL_FORM) {
        if (row == 1) return edit->fields.type == PLAT_SERIAL_FILE || edit->fields.type == PLAT_SERIAL_DEVICE;
        if (row >= 2) return edit->fields.type >= PLAT_SERIAL_TCP_LISTEN;
    }
    return 1;
}

static char *connection_field(connection_settings *edit, host_hardware_page page, unsigned row, size_t *size)
{
    host_connection_form *fields = &edit->fields;
    if ((page == HOST_HARDWARE_FORWARD_FORM || page == HOST_HARDWARE_SERIAL_FORM) && row == 2) {
        *size = sizeof fields->address;
        return fields->address;
    }
    if ((page == HOST_HARDWARE_FORWARD_FORM || page == HOST_HARDWARE_SERIAL_FORM) && row == 3) {
        *size = sizeof fields->port;
        return fields->port;
    }
    if (page == HOST_HARDWARE_FORWARD_FORM && row == 4) {
        *size = sizeof fields->guest;
        return fields->guest;
    }
    if (page == HOST_HARDWARE_SERIAL_FORM && row == 1) {
        *size = sizeof fields->path;
        return fields->path;
    }
    return NULL;
}

static int connection_configurable_row(unsigned row)
{
    return row == HOST_NET_FORWARDS ||
           (row >= HOST_CONNECTION_SERIAL_1 && row <= HOST_CONNECTION_SERIAL_4);
}

static unsigned connection_parent_row(host_hardware_page page, unsigned index)
{
    return page == HOST_HARDWARE_FORWARD_FORM ? HOST_NET_FORWARDS : HOST_CONNECTION_SERIAL_1 + index;
}
