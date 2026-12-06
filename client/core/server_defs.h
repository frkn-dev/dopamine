#ifndef SERVER_DEFS_H
#define SERVER_DEFS_H

#include <QObject>
#include "containers/containers_defs.h"

namespace frkn {
namespace server {
//QString getContainerName(frkn::DockerContainer container);
QString getDockerfileFolder(frkn::DockerContainer container);

}
}

#endif // SERVER_DEFS_H
