#include "server_defs.h"

QString frkn::server::getDockerfileFolder(frkn::DockerContainer container)
{
    return "/opt/amnezia/" + ContainerProps::containerToString(container);
}
