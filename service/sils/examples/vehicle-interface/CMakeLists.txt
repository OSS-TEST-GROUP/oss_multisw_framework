# vehicle-interface (VCU) -- unified single vECU binary on libsils_vecu.
#
# Runs sils::RunVehicleInterfaceVecu (AutowareFastDdsAdapter direct FastDDS 7 Sub / 7 Pub +
# VehicleInterfaceCore safety logic + pluggable IPlantBackend: inprocess/morai/carla/canonical).
# Links sils_vecu (port headers + FastDDS + TickControl), sils_vehicle_idl (canonical POD/IDL types),
# and sils_ros2_idl (Autoware/MORAI/CARLA ROS 2 DDS types).

add_executable(vehicle_interface src/main.cc)
target_include_directories(vehicle_interface PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(vehicle_interface PRIVATE sils_vecu sils_vehicle_idl sils_ros2_idl)

install(TARGETS vehicle_interface RUNTIME DESTINATION bin)
