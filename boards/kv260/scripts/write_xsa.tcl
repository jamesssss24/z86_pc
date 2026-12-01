# Write the hardware platform (XSA, with the bitstream) of a finished run.
# Arguments: the run's Vivado project and the XSA to write.
open_project [lindex $argv 0]
open_run impl_1
write_hw_platform -fixed -include_bit -force [lindex $argv 1]
