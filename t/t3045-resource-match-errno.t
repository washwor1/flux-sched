#!/bin/sh

test_description='Test that busy match replies do not depend on errno left by successful calls'

. $(dirname $0)/sharness.sh

# errno-clobber.so leaves errno = ENOMEM after every successful malloc,
# calloc and realloc, which POSIX allows.  A busy-but-satisfiable request
# must still come back busy rather than as an error.
shim="${SHARNESS_BUILD_DIRECTORY}/t/errno-clobber.so"
jobspec_dir="${SHARNESS_TEST_SRCDIR}/data/resource/jobspecs/satisfiability"
grugs="${SHARNESS_TEST_SRCDIR}/data/resource/grugs/tiny.graphml"
query="../../resource/utilities/resource-query"
# A build with DFTRACER_ANNOTATION_LEVEL > 0 links dftracer; keep it off so the
# test sees only Fluxion's errno handling.
export DFTRACER_ENABLE=0

if ! test -f "${shim}"; then
    skip_all='errno-clobber.so was not built'
    test_done
fi
if test_have_prereq ASAN || test -n "${LD_PRELOAD}"; then
    skip_all='cannot preload errno-clobber.so here'
    test_done
fi

test_expect_success 'create commands with busy-but-satisfiable requests' '
    cat > cmds <<-EOF
	match allocate ${jobspec_dir}/test010.yaml
	match allocate_with_satisfiability ${jobspec_dir}/test010.yaml
	match allocate_with_satisfiability ${jobspec_dir}/test012.yaml
	match allocate ${jobspec_dir}/test012.yaml
	match allocate_orelse_reserve ${jobspec_dir}/test012.yaml
	match allocate_with_satisfiability ${jobspec_dir}/test012.yaml
	match allocate ${jobspec_dir}/test010.yaml
	quit
	EOF
'

test_expect_success 'busy requests are reported busy' '
    ${query} -L ${grugs} -S CA -P low -F simple < cmds > plain.out 2> plain.err &&
    test $(grep -c "No matching resources found" plain.out) -eq 3 &&
    test $(grep -c "Unsatisfiable request" plain.out) -eq 0 &&
    test_must_be_empty plain.err
'

test_expect_success 'run again with errno clobbered after successful allocations' '
    ERRNO_CLOBBER_REPORT=report LD_PRELOAD=${shim} \
        ${query} -L ${grugs} -S CA -P low -F simple < cmds > shim.out 2> shim.err &&
    grep -E "^clobbers=[1-9]" report
'

test_expect_success 'no busy request is reported as an error' '
    test_must_fail grep "ERROR: traverser" shim.err
'

test_expect_success 'match output is unchanged' '
    test_cmp plain.out shim.out
'

test_done
