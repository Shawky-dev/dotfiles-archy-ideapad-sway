//! deskctl: the small jobs behind waybar, the lock screen and the screens' layout, in one program.

mod cover;
mod layout;
mod lockinfo;
mod media;
mod mpris;
mod sway;
mod text;
mod util;

const USAGE: &str =
    "usage: deskctl media | media-button prev|play|next|open|close | cover | layout [left|right|mirror|watch] | lock-info";

fn main() {
    let parent = util::parent();
    let args: Vec<String> = std::env::args().skip(1).collect();
    let args: Vec<&str> = args.iter().map(String::as_str).collect();
    let done = match args[..] {
        ["media"] => media::follow(parent),
        ["media-button", which] => {
            media::button(which);
            Ok(())
        }
        ["cover"] => {
            cover::print();
            Ok(())
        }
        ["layout"] => layout::apply(None),
        ["layout", "watch"] => layout::watch(),
        ["layout", side] => layout::apply(Some(side)),
        ["lock-info"] => lockinfo::run(parent),
        _ => Err(USAGE.into()),
    };
    if let Err(why) = done {
        util::complain(&why);
        std::process::exit(1);
    }
}
