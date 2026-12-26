#include "ui/MainView.h"
#include "SoundHelper.h"

static juce::File dataFolder()
{
    return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("Escapement");
}

class RigApp final : public juce::JUCEApplication
{
    struct Window final : juce::DocumentWindow
    {
        Window() : DocumentWindow ("Escapement", juce::Colour (0xff14161a), allButtons)
        {
            setUsingNativeTitleBar (true);
            auto* view = new MainView (dataFolder());
            setContentOwned (view, true);
            setResizable (true, false);
            centreWithSize (getWidth(), getHeight());
            view->attach (*this);
            setVisible (true);
            getContentComponent()->grabKeyboardFocus();
        }
        ~Window() override { static_cast<MainView*> (getContentComponent())->detach(); }
        void closeButtonPressed() override { juce::JUCEApplication::getInstance()->systemRequestedQuit(); }
    };

    static bool isHelper() { return getCommandLineParameterArray()[0] == prepareSwitch; }

    std::unique_ptr<juce::FileLogger> logger;
    std::unique_ptr<Window> window;

public:
    const juce::String getApplicationName() override    { return "Escapement"; }
    const juce::String getApplicationVersion() override { return "0.5.0"; }
    bool moreThanOneInstanceAllowed() override          { return isHelper(); }

    void initialise (const juce::String&) override
    {
        if (isHelper())
        {
            auto arguments = getCommandLineParameterArray();
            arguments.remove (0);
            std::_Exit (prepareSound (arguments)); // the result is on disk; the plugin needs no goodbye
        }
        const auto folder = juce::File::getSpecialLocation (juce::File::currentExecutableFile).getSiblingFile ("logs");
        logger = std::make_unique<juce::FileLogger> (folder.getChildFile ("escapement.log"),
                                                     "Started " + juce::Time::getCurrentTime().toString (true, true), 5 * 1024 * 1024);
        juce::Logger::setCurrentLogger (logger.get());
        window = std::make_unique<Window>();
    }

    void shutdown() override
    {
        window.reset();
        juce::Logger::writeToLog ("Clean exit");
        juce::Logger::setCurrentLogger (nullptr);
    }
};

START_JUCE_APPLICATION (RigApp)
