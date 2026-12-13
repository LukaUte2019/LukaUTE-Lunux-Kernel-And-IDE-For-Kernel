#include <LukaUTE.h>

int main() {
    Window window("My Code");

    window.setBackground(Color::DarkBlue);

    Label title("Welcome to LukaUtevski!");
    title.setPosition(30, 30);
    title.setColor(Color::White);
    window.add(title);

    Button button("Click me");
    button.setPosition(30, 100);
    button.setSize(150, 45);
    button.setColor(Color::Green);
    button.onClick([] {
        print("Hello from LukaUTE!");
        text(30, 180, Color::Yellow, "Button1 clicked!");
    });
    window.add(button);

    window.show();
    return 0;
}
