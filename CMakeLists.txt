cmake_minimum_required(VERSION 3.21)

project(
	psxrooms
	LANGUAGES    C CXX ASM
	VERSION      1.0.0
	DESCRIPTION  "4 rooms, tank controls, fixed cameras"
)

psn00bsdk_add_executable(rooms GPREL main.c)

psn00bsdk_add_cd_image(
	iso
	rooms
	iso.xml
	DEPENDS rooms system.cnf
)
