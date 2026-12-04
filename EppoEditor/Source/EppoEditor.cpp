#include "EditorLayer.h"
#include "Preferences.h"

#include <EppoEngine.h>
#include <Core/EntryPoint.h>

namespace Eppo
{
    class Editor final : public Application
    {
    public:
        Editor(ApplicationParams&& params, Preferences preferences)
            : Application(std::move(params))
        {
            PushLayer<EditorLayer>(std::move(preferences));
        }
    };

    auto CreateApplication(const int argc, char** argv) -> Application*
    {
        const CommandLineArgs args(argc, argv);
        Preferences preferences = Preferences::Load();

        ApplicationParams params{
            .Args = args,
            .RendererAPI = preferences.GraphicsAPI,
            .FontSize = preferences.FontSize,
        };

        const auto app = new Editor(std::move(params), std::move(preferences));

        return app;
    }
}
