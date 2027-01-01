// fugue_opendream: Fugue's `opendream` mode as a program of its own. $FUGUE_OPENDREAM can name it.
#include <string_view>
#include "opendream.h"

int main(int argc, char** argv) {
    // The launcher says the mode first, as it does to Fugue.
    if (argc > 1 && std::string_view(argv[1]) == "opendream") argc--, argv++;
    char name[] = "fugue_opendream";
    if (argc > 0) argv[0] = name;
    return openDreamMain(argc, argv);
}
