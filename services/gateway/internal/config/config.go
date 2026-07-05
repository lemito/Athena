package config

import (
	"fmt"
	"os"

	"gopkg.in/yaml.v3"
)

type ServerConfig struct {
	Port          int    `yaml:"port"`
	AdminTokenEnv string `yaml:"admin_token_env"`
}

type AuthConfig struct {
	JWTSecretEnv string `yaml:"jwt_secret_env"`
	JWTAlgorithm string `yaml:"jwt_algorithm"`
}

type RouteConfig struct {
	Path         string            `yaml:"path"`
	Method       string            `yaml:"method"`
	Target       string            `yaml:"target"`
	AuthRequired bool              `yaml:"auth_required"`
	PathParams   map[string]string `yaml:"path_params,omitempty"`
	TimeoutMs    int               `yaml:"timeout_ms,omitempty"`
}

type ServiceConfig struct {
	Name              string        `yaml:"name"`
	Transport         string        `yaml:"transport"`
	Address           string        `yaml:"address"`
	DefaultTimeoutMs  int           `yaml:"default_timeout_ms"`
	Routes            []RouteConfig `yaml:"routes"`
}

type GatewayConfig struct {
	Server   ServerConfig    `yaml:"server"`
	Auth     AuthConfig      `yaml:"auth"`
	Services []ServiceConfig `yaml:"services"`
}

func Load(path string) (*GatewayConfig, error) {
	data, err := os.ReadFile(path)
	if err != nil {
		return nil, fmt.Errorf("read config: %w", err)
	}

	var cfg GatewayConfig
	if err := yaml.Unmarshal(data, &cfg); err != nil {
		return nil, fmt.Errorf("parse config: %w", err)
	}

	if env := cfg.Auth.JWTSecretEnv; env != "" {
		if _, ok := os.LookupEnv(env); !ok {
			return nil, fmt.Errorf("env %s not set", env)
		}
	}

	if env := cfg.Server.AdminTokenEnv; env != "" {
		if _, ok := os.LookupEnv(env); !ok {
			return nil, fmt.Errorf("env %s not set", env)
		}
	}

	return &cfg, nil
}
