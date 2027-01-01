#include <locale.h>

// A real library constructor, but deliberately no plugin_instance export.
namespace
{
const auto previous = uselocale(LC_GLOBAL_LOCALE);
}
