# Kumihimo

[![Integration](https://github.com/animu-sphere/kumihimo/actions/workflows/integration.yml/badge.svg?branch=main)](https://github.com/animu-sphere/kumihimo/actions/workflows/integration.yml)

Kumihimo is a deterministic GPU-native UI runtime for humans and agents, built for the animu-sphere ecosystem. Declarative, backend-neutral documents and explicit C++ ownership let people and machines inspect, operate, replay and verify the same UI through one semantic model.

Ordinary application UI is written through a high-level C++ authoring surface and composed widgets; lower-level APIs stay available for advanced host integration. The host owns application state, windows, devices and frame scheduling, and Kumihimo owns the UI runtime, as the [architecture](docs/architecture/overview.md) defines.

## Get started

- [Getting Started](docs/guides/getting-started.md) builds and runs a small C++ application from the checkout.
- [Your first app](docs/guides/first-app.md) explains its composition and host boundary, ready to copy.
- The [Settings starter](docs/guides/settings-starter.md), [Renderer telemetry](docs/guides/renderer-diagnostics.md) panel and [Hierarchy / Inspector](docs/guides/inspector-hierarchy.md) are larger applications to read and copy from.

## Learn more

- [Documentation index](docs/README.md), including which page owns each kind of information.
- [Vision](docs/product/vision.md), [principles](docs/product/principles.md), [use cases](docs/product/use-cases.md) and [non-goals](docs/product/non-goals.md).
- [Support matrix](docs/reference/support-matrix.md): what is implemented and validated. Intended uses and roadmap version labels are not support claims.
- [Active work](docs/roadmap/current.md) and [future candidates](docs/roadmap/backlog.md).
- [Development](docs/guides/development.md), [testing](docs/guides/testing.md), [contributing](CONTRIBUTING.md) and the [changelog](CHANGELOG.md).

## Community

Follow the [code of conduct](CODE_OF_CONDUCT.md). Report vulnerabilities privately as described in the [security policy](SECURITY.md).

## License

Kumihimo is licensed under the [Apache License 2.0](LICENSE). Third-party tools and SDKs used by optional modules are listed in [third-party notices](THIRD_PARTY_NOTICES.md). Kumihimo grants no rights to third-party fonts that applications load; see [font licensing](docs/reference/dependencies.md#font-licensing).
