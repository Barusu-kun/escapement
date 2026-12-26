#pragma once
#include "StageView.h"

// Text you can choose. The accent line marks the one in use.
class Option final : public juce::Button
{
public:
    Option (const juce::String& label, std::function<void()> action) : Button (label)
    {
        setMouseClickGrabsKeyboardFocus (false);
        onClick = std::move (action);
    }

    int idealWidth() const { return juce::roundToInt (juce::GlyphArrangement::getStringWidth (theme().getFont (theme().bodySize, true), getName())) + 2; }

private:
    void paintButton (juce::Graphics& g, bool over, bool) override
    {
        const auto& t = theme();
        const auto on = getToggleState(), focused = hasKeyboardFocus (false);
        g.setColour (on || over || focused ? t.text : t.textMuted);
        g.setFont (t.getFont (t.bodySize, on));
        g.drawFittedText (getName(), getLocalBounds(), juce::Justification::centredLeft, 1, 0.8f);
        if (focused) g.drawRect (getLocalBounds().reduced (0, 4), 1);
        g.setColour (t.accent);
        if (on) g.fillRect (getLocalBounds().removeFromBottom (2));
    }
};

// One line of a settings page: a label, then live text, choices and actions. All parts but the label are optional.
struct Row
{
    struct Action { juce::String label, key; std::function<void()> run; bool confirm = false; };

    juce::String label;
    std::function<juce::String()> text;
    std::function<bool()> problem;      // draws the text in the accent
    float textEms = 0;                  // a fixed width puts choices and actions beside the text; 0 puts them below
    std::function<juce::StringArray()> options;
    std::function<int()> chosen;
    std::function<void (int)> choose;
    std::vector<Action> actions;
    bool stacked = false;               // one choice per line, for long names
};

class RowList final : public juce::Component
{
public:
    std::function<void()> onChange; // after any choice or action

    void setRows (std::vector<Row> newRows)
    {
        items.clear();
        for (auto& r : newRows)
        {
            auto* item = items.add (new Item());
            item->row = std::move (r);
            for (auto& a : item->row.actions)
            {
                auto* button = item->actions.add (new Command (a.key, a.label, true, {}));
                button->onClick = [this, item, button, &a] { press (*item, *button, a); };
                addAndMakeVisible (button);
            }
        }
        refresh();
        repaint();
    }

    void refresh()
    {
        auto moved = false;
        for (auto* item : items)
        {
            auto& r = item->row;
            if (r.options)
            {
                if (const auto names = r.options(); names != item->names)
                {
                    item->names = names;
                    item->options.clear();
                    for (int i = 0; i < names.size(); ++i)
                    {
                        auto* option = item->options.add (new Option (names[i], [this, choose = r.choose, i] { later ([choose, i] { choose (i); }); }));
                        addAndMakeVisible (option);
                    }
                    moved = true;
                }
                const auto chosen = r.chosen();
                for (int i = 0; i < item->options.size(); ++i) item->options[i]->setToggleState (i == chosen, juce::dontSendNotification);
            }
            if (item->armedUntil != 0 && juce::Time::getMillisecondCounter() > item->armedUntil) disarm (*item);

            const auto text = r.text ? r.text() : juce::String();
            const auto alert = r.problem && r.problem();
            if (text == item->shown && alert == item->alert) continue;
            moved |= text.isEmpty() != item->shown.isEmpty();
            item->shown = text;
            item->alert = alert;
            repaint (item->textArea);
        }
        if (moved && getWidth() > 0) setSize (getWidth(), arrange (getWidth()));
    }

    // Places everything for this width and returns the height it needs.
    int arrange (int width)
    {
        const auto& t = theme();
        const auto row = juce::roundToInt (t.rowHeight), gap = juce::roundToInt (t.gap), column = juce::roundToInt (juce::jmin (t.bodySize * 10, (float) width * 0.28f));
        auto y = 0;
        for (auto* item : items)
        {
            const auto& r = item->row;
            const auto left = r.label.isEmpty() ? 0 : column;
            item->labelArea = { 0, y, column - gap, row };
            auto x = left;
            const auto hasControls = ! item->options.isEmpty() || ! item->actions.isEmpty();
            const auto beside = r.textEms > 0 && hasControls;
            const auto textWidth = beside ? juce::jmin (juce::roundToInt (r.textEms * t.bodySize), width - left) : width - left;
            item->textArea = { left, y, textWidth, row };
            if (r.text && item->shown.isNotEmpty())
            {
                if (beside) x += textWidth;
                else if (hasControls) y += row;
            }
            const auto place = [&] (juce::Button& b, int w, int space)
            {
                w = juce::jmin (w, width - left);
                if (x > left && (x + w > width || (r.stacked && space != gap))) { x = left; y += row + (space == gap ? gap : 0); }
                b.setBounds (x, y, w, row);
                x += w + space;
            };
            for (auto* o : item->options) place (*o, o->idealWidth(), juce::roundToInt (t.margin));
            if (r.stacked && x > left && ! item->actions.isEmpty()) { x = left; y += row + gap; }
            for (int i = 0; i < item->actions.size(); ++i) place (*item->actions[i], commandWidth (r.actions[(size_t) i]), gap);
            y += row + (item->actions.isEmpty() && item->options.isEmpty() ? 0 : gap);
        }
        repaint();
        return y;
    }

private:
    struct Item
    {
        Row row;
        juce::OwnedArray<Option> options;
        juce::OwnedArray<Command> actions;
        juce::StringArray names;
        juce::String shown;
        bool alert = false;
        juce::uint32 armedUntil = 0;
        juce::Rectangle<int> labelArea, textArea;
    };

    static constexpr const char* confirmText = "Press again";

    static int commandWidth (const Row::Action& a)
    {
        const auto& t = theme();
        const auto width = [] (const juce::Font& f, const juce::String& s) { return juce::GlyphArrangement::getStringWidth (f, s); };
        const auto strong = t.getFont (t.bodySize, true);
        const auto label = juce::jmax (width (strong, a.label), a.confirm ? width (strong, confirmText) : 0.0f);
        return juce::jmax (juce::roundToInt (t.rowHeight), juce::roundToInt (label + 4 * Command::inset + (a.key.isEmpty() ? 0.0f : 2 * (width (t.getFont (t.smallSize), a.key) + t.gap))));
    }

    // Runs after the click is over, because the action may replace the button itself.
    void later (std::function<void()> action)
    {
        juce::MessageManager::callAsync ([safe = SafePointer<RowList> (this), action = std::move (action)]
        {
            if (safe == nullptr) return;
            action();
            if (safe != nullptr && safe->onChange) safe->onChange();
        });
    }

    void press (Item& item, Command& button, const Row::Action& a)
    {
        if (a.confirm && button.getName() != confirmText)
        {
            disarm (item);
            button.setName (confirmText);
            button.repaint();
            item.armedUntil = juce::Time::getMillisecondCounter() + 4000;
            return;
        }
        disarm (item);
        later (a.run);
    }

    static void disarm (Item& item)
    {
        item.armedUntil = 0;
        for (int i = 0; i < item.actions.size(); ++i)
        {
            item.actions[i]->setName (item.row.actions[(size_t) i].label);
            item.actions[i]->repaint();
        }
    }

    void paint (juce::Graphics& g) override
    {
        const auto& t = theme();
        for (auto* item : items)
        {
            g.setFont (t.getFont (t.bodySize));
            g.setColour (t.textMuted);
            g.drawFittedText (item->row.label, item->labelArea, juce::Justification::centredLeft, 1, 0.8f);
            g.setFont (t.getFont (t.bodySize, item->alert, true));
            g.setColour (item->alert ? t.accent : t.text);
            g.drawFittedText (item->shown, item->textArea, juce::Justification::centredLeft, 2, 0.8f);
        }
    }

    juce::OwnedArray<Item> items;
};
