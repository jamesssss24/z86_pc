# Snapshot z86 CPU RTL and generated microcode ROM images into an immutable build copy.
proc snapshot_rtl {root out} {
    set manifest [open [file join $root rtl files.f]]
    set names [split [read $manifest] \n]
    close $manifest
    set hashes [open [file join $out sources.sha256] w]
    # $readmemh inputs belong to the immutable build, just like the RTL. Point
    # synthesis workers at that copy even when their working directory changes.
    set image_dir [file join $out sources .build microcode-rtl]
    file mkdir $image_dir
    foreach name [concat [glob -directory [file join $root .build microcode-rtl] *.mem] \
                         [list [file join $root .build microcode-rtl manifest.json]]] {
        set copy [file join $image_dir [file tail $name]]
        file copy -force $name $copy
        puts $hashes "[lindex [exec sha256sum $copy] 0]  .build/microcode-rtl/[file tail $name]"
    }
    set defines [get_property verilog_define [current_fileset]]
    lappend defines "Z86_MICROCODE_DIR=\"$image_dir\""
    set_property verilog_define $defines [current_fileset]
    foreach name $names {
        if {[file extension $name] ni {.sv .v} || [string match "tests/*" $name]} {continue}
        set copy [file join $out sources $name]
        file mkdir [file dirname $copy]
        file copy -force [file join $root $name] $copy
        puts $hashes "[lindex [exec sha256sum $copy] 0]  $name"
        if {[file extension $name] eq ".sv"} {read_verilog -sv $copy} else {read_verilog $copy}
    }
    close $hashes
}
