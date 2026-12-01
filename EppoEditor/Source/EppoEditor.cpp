#include "EditorLayer.h"

#include <EppoEngine.h>
#include <Core/EntryPoint.h>

#include <string_view>

namespace Eppo
{
    class Editor final : public Application
    {
    public:
        explicit Editor(ApplicationParams&& params)
            : Application(std::move(params))
        {
            PushLayer<EditorLayer>();
        }
    };

    auto CreateApplication(const int argc, char** argv) -> Application*
    {
        const CommandLineArgs args(argc, argv);
        ApplicationParams params{
            .Args = args,
        };

        for (int i = 1; i < args.Argc; i++)
        {
            if (std::string_view(args[i]) == "--dx12-legacy-barriers")
                params.EnableDX12EnhancedBarriers = false;
        }

        const auto app = new Editor(std::move(params));

        return app;
    }
}
