/*
 * evolution-reply-from-to: module entry points.
 */
#include <gmodule.h>

#include "rft-config-page.h"
#include "rft-reply.h"

void e_module_load (GTypeModule *type_module);
void e_module_unload (GTypeModule *type_module);

/**
 * e_module_load:
 * @type_module: the module, as passed by Evolution's module loader
 *
 * Registers all extension types; Evolution instantiates them itself.
 */
G_MODULE_EXPORT void
e_module_load (GTypeModule *type_module)
{
	rft_reply_register_types (type_module);
	rft_config_page_register_types (type_module);
}

/**
 * e_module_unload:
 * @type_module: the module
 *
 * Nothing to release: dynamic types stay registered for the process.
 */
G_MODULE_EXPORT void
e_module_unload (GTypeModule *type_module)
{
	(void) type_module;
}
