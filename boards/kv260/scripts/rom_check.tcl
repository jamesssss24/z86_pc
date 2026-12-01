# Synthesis check verifying every microcode ROM image was read before place & route.
# A completed synthesis run can still discard ROM initialization with only a
# warning (notably $readmemh on packed-struct arrays). Require evidence that
# every decoder image was read before spending time on placement and routing.
proc z86_check_rom_images {runs} {
    set logs ""
    foreach log [concat [glob -nocomplain [file join $runs *synth_1 runme.log]] \
                        [glob -nocomplain [file join $runs *synth_1 *.vds]]] {
        set handle [open $log r]
        append logs [read $handle]
        close $handle
    }
    if {[string first {ignoring malformed $readmem task} $logs] >= 0} {
        error "ROM initialization was ignored during synthesis"
    }
    set images {msrom_rows_0.mem msrom_rows_1.mem msrom_rows_2.mem
                msrom_pre_0.mem msrom_pre_1.mem msrom_pre_2.mem
                xlat_rows_0.mem xlat_rows_1.mem xlat_rows_2.mem xlat_rows_3.mem
                xlat_pre_0.mem xlat_pre_1.mem xlat_pre_2.mem xlat_pre_3.mem
                msrom_predecode.mem xlat_predecode.mem crom.mem fprom.mem}
    if {![info exists ::z86_defines] ||
        [lsearch -exact $::z86_defines Z86_PROFILE_LITE] < 0} {
        lappend images simple_xlat.mem simple_xlat_predecode.mem
    }
    foreach image $images {
        if {[string first "/$image' is read successfully" $logs] < 0} {
            error "No successful synthesis ROM initialization recorded for $image"
        }
    }
    # Guard against Vivado constant-folding RRF temp_valid_q bits (e.g. T2/T4/MACRO_LEN/MACRO_IP).
    foreach idx {2 4 16 18} {
        if {[llength [get_cells -quiet -hier -regexp ".*committed_registers/temp_valid_q_reg\\\[$idx\\\]$"]] == 0} {
            error "Synthesis dropped RRF committed_registers/temp_valid_q_reg[$idx]"
        }
    }
}
