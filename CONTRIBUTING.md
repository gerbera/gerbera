# Contributing

We welcome pull requests from everyone!

Gerbera was originally based on MediaTomb which is an old project that we are working on modernising - there are a lot of cobwebs 🕸 .

For new code please use "modern" C++ (up to 17) constructs where possible.

1. Fork this repo.

2. Clone your fork:

    `git clone git@github.com:your-username/gerbera.git`

2. Make your change.

3. Push to your fork

4. [Submit a pull request](https://github.com/gerbera/gerbera/compare).

Some things that will increase the chance that your pull request is accepted:

* Stick to [Webkit style](https://webkit.org/code-style-guidelines/).
* Format your code with `clang-format`.
* Ensure your code works as expected by running it.
* Write a [good commit message](http://tbaggery.com/2008/04/19/a-note-about-git-commit-messages.html).

It is also a good idea to run cmake with`-DCMAKE_EXPORT_COMPILE_COMMANDS=ON -DCMAKE_CXX_FLAGS="-Werror"`
options for development.

# Remarks on AI

For those who love to engage their AI agents on gerbera code: if you spend time and credits on filing
elaborate bug and security reports, spend a little more of each and create a PR. Also be as kind
and tell you model to stay on short technical terms and refrain from providing details on all the
stuff you did locally if it does not contribute to understanding the issue or code.
**Team Gerbera is the Human In The Loop.**
