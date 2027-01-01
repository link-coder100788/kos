#!/bin/zsh
set -e
cd "${0:A:h}"
version="0.1.2"
echo "Quicksilver $version, KOS' interactive build and run manager"

if [[ $# -eq 0 ]]; then
    echo "Started quicksilver with no arguments"
    actions=("Run" "Build" "Clean" "Stats" "Exit")
    PS3="Select Action: "
    select action in "${actions[@]}"; do
        case "$action" in
            "Run")
                echo "Starting KOS..."
                runopts=("Run" "Run recommended" "Run with GUI" "Run with GUI recommended")
                PS3="Select Run Option: "
                select option in "${runopts[@]}"; do
                    case "$option" in
                        "Run")
                            echo "Running KOS..."
                            make run
                            break
                            ;;
                        "Run recommended")
                            echo "Running KOS w/ recommended options..."
                            ACCEL=hvf LOG="warn,console=warn" FWD="tcp::2222-:22 tcp::2223-:80" make run
                            break
                            ;;
                        "Run with GUI")
                            echo "Running KOS w/ GUI"
                            make run-gui
                            break
                            ;;
                        "Run with GUI recommended")
                            echo "Running KOS w/ GUI and recommended options..."
                            ACCEL=hvf LOG="warn,console=warn" FWD="tcp::2222-:22 tcp::2223-:80" make run-gui
                            break
                            ;;
                        *)
                            echo "Invalid selection: $REPLY. Please enter a number between 1 and ${#runopts[@]}."
                            ;;
                    esac
                done
                break
                ;;
            "Build")
                echo "Building KOS..."
                buildopts=("Kernel" "Pi" "OTP" "OpenJDK" "Qemu" "Disk" "Web" "Update")
                PS3="Select Build Option: "
                select option in "${buildopts[@]}"; do
                    case "$option" in
                        "Kernel")
                            echo "Running make"
                            make
                            break
                            ;;
                        "Pi")
                            echo "Running make sdcard"
                            make sdcard
                            break
                            ;;
                        "OTP")
                            echo "Running make otp"
                            make otp
                            break
                            ;;
                        "OpenJDK")
                            echo "Running make openjdk"
                            make openjdk
                            break
                            ;;
                        "Qemu")
                            echo "Running make qemu"
                            make qemu
                            break
                            ;;
                        "Disk")
                            echo "Running make disk"
                            make disk
                            break
                            ;;
                        "Web")
                            echo "Running make web-serve"
                            make web-serve
                            break
                            ;;
                        "Update")
                            echo "Running make update"
                            make update
                            break
                            ;;
                        *)
                            echo "Invalid selection: $REPLY. Please enter a number between 1 and ${#buildopts[@]}."
                            ;;
                    esac
                done
                break
                ;;
            "Clean")
                echo "Cleaning KOS build folder"
                read -q "?This deletes build/ (OTP, OPENJDK, QEMU). Continue? [y/N] " || { echo; break; }
                echo
                make clean
                break
                ;;
            "Stats")
                echo "Printing code stats (requires tokei, cargo install tokei)"
                tokei . -e target -e ports -e build -e kernel/crates/lighthouse -e kernel/crates/embedded-tls -e kernel/crates/rust_h264 -e tools/qemu -e tools/tinycc -e tools/glslang -e tools/spirv-cross
                break
                ;;
            "Exit")
                break
                ;;
            *)
                echo "Invalid selection: $REPLY. Please enter a number between 1 and ${#actions[@]}."
                ;;
        esac
    done
else
    echo "Started quicksilver with arguments, passing them into make (make $*)"
    make "$@"
fi
