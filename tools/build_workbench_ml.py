"""Build a local Workbench plus CM55 ML regression experiment."""
import argparse
import shlex
import shutil

from e84 import WORKSPACE, cyg, mtb_bash


MAILBOX = r"""
/* Last 32 bytes of the dedicated noncached CM33/CM55 shared SRAM region.
 * The CM33 linker asserts that its shared allocations stop before the mailbox. */
#define WB_ML ((volatile uint32_t *)(CYMEM_m33_m55_shared_START + CYMEM_m33_m55_shared_SIZE - 32u))
enum { WB_BOOT = 0, WB_READY, WB_START, WB_RUNNING, WB_DONE, WB_FAILED };
"""

CM33_HANDLER = r"""
    } else if (!strcmp(c, "ml status")) {
        printf("{\"cmd\":\"ml\",\"state\":%lu,\"result\":%lu,\"correct\":%lu,\"count\":%lu}\r\n",
               (unsigned long)WB_ML[0], (unsigned long)WB_ML[1],
               (unsigned long)WB_ML[2], (unsigned long)WB_ML[3]);
    } else if (!strcmp(c, "ml run")) {
        if (WB_ML[0] != WB_READY && WB_ML[0] != WB_DONE) { err("CM55 ML is not ready"); return; }
        WB_ML[0] = WB_START;
        __DMB();
        __SEV();
        ok("ml run");
""".replace('!strcmp(c, "ml status")', '!strcmp(c, "ml") && argc == 2 && !strcmp(argv[1], "status")').replace('!strcmp(c, "ml run")', '!strcmp(c, "ml") && argc == 2 && !strcmp(argv[1], "run")')


def replace(text, old, new):
    if text.count(old) != 1:
        raise RuntimeError(f"Unexpected source layout near {old[:90]!r}.")
    return text.replace(old, new)


def edit(path, transform):
    path.write_text(transform(path.read_text(encoding="utf-8")), encoding="utf-8")


def assemble():
    base = WORKSPACE / "e84-workbench"
    profiler = WORKSPACE / "22-ml-profiler"
    target = WORKSPACE / "e84-workbench-ml"
    ignored = shutil.ignore_patterns("build", ".git", ".vscode", ".mtbqueryapi", ".ninja_log",
                                     "*.code-workspace")
    if target.exists():
        raise RuntimeError(f"{target} already exists. Use --rebuild to continue.")
    shutil.copytree(base, target, ignore=ignored)
    shutil.copytree(profiler / "proj_cm55", target / "proj_cm55", dirs_exist_ok=True, ignore=ignored)
    shutil.copytree(profiler / "shared_src", target / "shared_src")
    shutil.copyfile(profiler / "ml_profiler.mk", target / "ml_profiler.mk")
    with (target / "common.mk").open("a", encoding="utf-8") as mk:
        mk.write("\nML_PROFILER_CPU=cm55\nML_VALIDATION_SOURCE=local\n")

    edit(target / "proj_cm33_ns/main.c", lambda s:
         replace(replace(replace(s, "#include <math.h>", "#include <math.h>\n" + MAILBOX),
                         '    } else if (!strcmp(c, "wifi")) {',
                         CM33_HANDLER + '    } else if (!strcmp(c, "wifi")) {'),
                 "    Cy_SysEnableCM55(MXCM55", "    for (unsigned i = 0; i < 4; ++i) WB_ML[i] = 0;\n"
                 "    __DMB();\n    Cy_SysEnableCM55(MXCM55"))
    cm55 = target / "proj_cm55/main.c"
    def adapt_ml(s):
        s = replace(s, '#include "cybsp.h"', '#include "cybsp.h"\n' + MAILBOX)
        s = replace(s, '    app_retarget_io_init(UART_DEFAULT_STREAM_BAUD_RATE);', '')
        for statement, phase in (
            ("result = cybsp_init();", 10),
            ("mtb_ml_init(MTB_ML_PRIORITY);", 11),
            ("result = ml_validation_init(PROFILE_CONFIGURATION, &model_bin);", 12),
            ("result = elapsed_timer_init();", 13),
        ):
            if phase in (12, 13):
                replacement = f"WB_ML[0] = {phase};\n    " + statement + (
                    "\n    if (result != CY_RSLT_SUCCESS) { WB_ML[1] = result; __DMB(); WB_ML[0] = WB_FAILED; }"
                )
            else:
                replacement = f"WB_ML[0] = {phase};\n    " + statement
            s = replace(s, statement, replacement)
        start = s.index('    for (;;)\n    {\n#if USE_STREAM_DATA')
        end = s.index('\n}\n#endif /* ML_PROFILER_CM55 */', start)
        s = s[:start] + r"""    WB_ML[0] = WB_READY;
    for (;;) {
        while (WB_ML[0] != WB_START) __WFE();
        WB_ML[0] = WB_RUNNING;
        WB_ML[2] = 0;
        WB_ML[3] = 0;
        result = ml_validation_local_task();
        WB_ML[1] = result;
        __DMB();
        WB_ML[0] = result == CY_RSLT_SUCCESS && WB_ML[3] && WB_ML[2] == WB_ML[3]
            ? WB_DONE : WB_FAILED;
    }""" + s[end:]
        return s
    edit(cm55, adapt_ml)
    # A profiling library may call printf even without retarget initialization.
    # Discard CM55 stdout so it never owns or writes to the kit UART.
    edit(target / "proj_cm55/Makefile", lambda s: replace(s, "include $(CY_TOOLS_DIR)/make/start.mk",
         "LDFLAGS+=-Wl,--wrap=_write\ninclude $(CY_TOOLS_DIR)/make/start.mk"))
    (target / "proj_cm55/quiet_stdio.c").write_text(
        "int __wrap__write(int fd, const void *buffer, int length)\n"
        "{ (void)fd; (void)buffer; return length; }\n", encoding="utf-8")
    linker = target / "bsps/TARGET_APP_KIT_PSE84_AI/COMPONENT_CM33/TOOLCHAIN_GCC_ARM/pse84_ns_cm33.ld"
    edit(linker, lambda s: replace(s, "    } > m33_m55_shared",
         '    } > m33_m55_shared\n'
         '    ASSERT(ADDR(.cy_shared_socmem) + SIZEOF(.cy_shared_socmem) <= '
         'ORIGIN(m33_m55_shared) + LENGTH(m33_m55_shared) - 32, "Workbench ML mailbox overlaps shared data")'))
    validation = target / "shared_src/ml_validation.c"
    def adapt_validation(s):
        s = replace(s, "        test_result = (success_rate >= SUCCESS_RATE);",
                    "        test_result = (success_rate >= SUCCESS_RATE);\n"
                    "        if (output_idx == 0) { WB_ML[2] = correct_result[output_idx]; WB_ML[3] = total_count; }")
        # Insert the mailbox after the headers and before the validation function bodies.
        s = replace(s, '#include "ml_validation.h"', '#include "cybsp.h"\n#include "ml_validation.h"')
        return replace(s, "cy_rslt_t ml_validation_local_task(void)", MAILBOX + "\ncy_rslt_t ml_validation_local_task(void)")
    edit(validation, adapt_validation)
    return target


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--rebuild", action="store_true")
    arg = parser.parse_args()
    app = WORKSPACE / "e84-workbench-ml" if arg.rebuild else assemble()
    raise SystemExit(mtb_bash(f"cd {shlex.quote(cyg(app))} && make getlibs && make build -j12 TOOLCHAIN=GCC_ARM"))
