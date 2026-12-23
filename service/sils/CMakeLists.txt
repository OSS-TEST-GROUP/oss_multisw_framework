cmake_minimum_required(VERSION 3.5)

project ( "sils" )

## Sub Directory
add_subdirectory ( vecu )

# Single vehicle_interface vECU executable built on sils_vecu.
# Added after vecu so the sils_vecu target exists.
option(SILS_BUILD_EXAMPLES "Build the vECU executable (vehicle-interface)" ON)
if(SILS_BUILD_EXAMPLES)
    add_subdirectory ( examples )
endif()
