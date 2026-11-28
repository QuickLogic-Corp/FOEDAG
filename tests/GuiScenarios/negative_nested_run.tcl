# gui-test: sync
# expect: FAIL: gui_test_run: a run is already active
gui_start
gui_test_run negative_nested_run.tcl
