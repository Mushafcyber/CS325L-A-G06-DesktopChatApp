# CS325L-A-G06-DesktopChatApp

Air University Islamabad • CS-325L • Section A • G06

Initial repository scaffold. The untouched MIT xv6-riscv source is in xv6/ with its LICENSE. The desktop implementation and submission artifacts are still to be developed by the team. Update this README as each component is implemented.

| Directory | Owner | Scope |
| --- | --- | --- |
| module1-242730 | Mushaf Abbas Ali | Server and rooms |
| module2-242832 | Muhammad Abdullah | Chat client |
| module3-242745 | Abdul Ahad | File transfer |
| app | Shared | Qt main window and .pro |
| extra-feature | Shared | Group pause and resume |
| xv6 | Shared | Separate commits for each member's kernel work |
| patches | Individual and combined | Generated from committed xv6 history |
| graphs | Shared | CSV and graph images |
| report | Shared | Final report PDF |

On Ubuntu Desktop, install build-essential, qtbase5-dev, pkg-config, python3 and python3-matplotlib. After integration run bash run.sh. Use make test with the application closed, and make graphs for the experiments. Use make -C xv6 CPUS=1 qemu with a RISC-V toolchain and QEMU 7.2 or later. Never commit compiled output or local chat logs.

Project scaffold adapted from an AI-assisted reference. Document actual contributions and assistance according to course guidance.
