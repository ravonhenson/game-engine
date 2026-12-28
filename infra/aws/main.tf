variable "account_id" {
  description = "The AWS account explicitly selected for this lab."
  type        = string
  validation {
    condition     = can(regex("^[0-9]{12}$", var.account_id))
    error_message = "Provide the 12-digit AWS account ID."
  }
}

variable "zone" {
  description = "A standard Availability Zone offering c7i.xlarge, e.g. us-east-2a."
  type        = string
  validation {
    condition     = can(regex("^[a-z]{2}-[a-z]+-[0-9]+[a-z]$", var.zone))
    error_message = "Choose a standard Availability Zone."
  }
}

variable "operator_cidr" {
  description = "One SSH source IPv4 address with a /32 prefix."
  type        = string
  validation {
    condition     = can(cidrnetmask(var.operator_cidr)) && endswith(var.operator_cidr, "/32")
    error_message = "SSH access requires a single IPv4 /32."
  }
}

variable "public_key" {
  description = "OpenSSH public key for the lab."
  type        = string
  validation {
    condition     = can(regex("^ssh-ed25519 [A-Za-z0-9+/=]+( [^\n]+)?$", trimspace(var.public_key)))
    error_message = "Provide an Ed25519 .pub key."
  }
}

variable "shutdown_minutes" {
  description = "Minutes after boot until each instance terminates itself as a cost fallback."
  type        = number
  default     = 60
  validation {
    condition     = var.shutdown_minutes >= 30 && var.shutdown_minutes <= 180 && floor(var.shutdown_minutes) == var.shutdown_minutes
    error_message = "Choose a whole number of minutes from 30 to 180."
  }
}

variable "link_test" {
  description = "Enable private, worker-initiated iperf3 calibration for this lab."
  type        = bool
  default     = false
}

variable "worker_hosts" {
  description = "Load generator machines. Each needs 4 vCPUs of quota beyond the server."
  type        = number
  default     = 2
  validation {
    condition     = contains([2, 3], var.worker_hosts)
    error_message = "Choose two or three worker machines."
  }
}

locals {
  region        = substr(var.zone, 0, length(var.zone) - 1)
  instance_type = "c7i.xlarge"
  roles         = concat(["server"], [for i in range(var.worker_hosts) : "worker-${i + 1}"])
}

provider "aws" {
  region              = local.region
  allowed_account_ids = [var.account_id]
  default_tags {
    tags = { Project = "siege-udp-lab" }
  }
}

data "aws_servicequotas_service_quota" "standard" {
  service_code = "ec2"
  quota_code   = "L-1216C47A"
}

data "aws_ami" "ubuntu" {
  most_recent = true
  owners      = ["099720109477"]
  filter {
    name   = "name"
    values = ["ubuntu/images/hvm-ssd-gp3/ubuntu-noble-24.04-amd64-server-*"]
  }
}

resource "aws_vpc" "lab" {
  cidr_block = "10.77.0.0/24"
  lifecycle {
    precondition {
      condition     = data.aws_servicequotas_service_quota.standard.value >= 4 * length(local.roles)
      error_message = "Each c7i.xlarge instance requires 4 Standard On-Demand vCPUs in this region."
    }
  }
}

resource "aws_subnet" "lab" {
  vpc_id            = aws_vpc.lab.id
  availability_zone = var.zone
  cidr_block        = aws_vpc.lab.cidr_block
}

resource "aws_internet_gateway" "lab" {
  vpc_id = aws_vpc.lab.id
}

resource "aws_route" "bootstrap" {
  route_table_id         = aws_vpc.lab.main_route_table_id
  destination_cidr_block = "0.0.0.0/0"
  gateway_id             = aws_internet_gateway.lab.id
}

resource "aws_security_group" "lab" {
  for_each    = toset(["management", "server", "worker"])
  name_prefix = "siege-${each.key}-"
  vpc_id      = aws_vpc.lab.id
}

resource "aws_vpc_security_group_ingress_rule" "ssh" {
  security_group_id = aws_security_group.lab["management"].id
  cidr_ipv4         = var.operator_cidr
  ip_protocol       = "tcp"
  from_port         = 22
  to_port           = 22
}

resource "aws_vpc_security_group_egress_rule" "packages" {
  for_each          = toset(["80", "443"])
  security_group_id = aws_security_group.lab["management"].id
  cidr_ipv4         = "0.0.0.0/0"
  ip_protocol       = "tcp"
  from_port         = tonumber(each.key)
  to_port           = tonumber(each.key)
}

resource "aws_vpc_security_group_ingress_rule" "match" {
  security_group_id            = aws_security_group.lab["server"].id
  referenced_security_group_id = aws_security_group.lab["worker"].id
  ip_protocol                  = "udp"
  from_port                    = 4040
  to_port                      = 4040
}

resource "aws_vpc_security_group_egress_rule" "match" {
  security_group_id            = aws_security_group.lab["worker"].id
  referenced_security_group_id = aws_security_group.lab["server"].id
  ip_protocol                  = "udp"
  from_port                    = 4040
  to_port                      = 4040
}

resource "aws_vpc_security_group_ingress_rule" "link_test" {
  count                        = var.link_test ? 1 : 0
  security_group_id            = aws_security_group.lab["server"].id
  referenced_security_group_id = aws_security_group.lab["worker"].id
  ip_protocol                  = "tcp"
  from_port                    = 5201
  to_port                      = 5200 + var.worker_hosts
}

resource "aws_vpc_security_group_egress_rule" "link_test" {
  count                        = var.link_test ? 1 : 0
  security_group_id            = aws_security_group.lab["worker"].id
  referenced_security_group_id = aws_security_group.lab["server"].id
  ip_protocol                  = "tcp"
  from_port                    = 5201
  to_port                      = 5200 + var.worker_hosts
}

resource "aws_placement_group" "lab" {
  name         = "siege-${aws_vpc.lab.id}"
  strategy     = "spread"
  spread_level = "rack"
}

resource "aws_key_pair" "lab" {
  key_name_prefix = "siege-"
  public_key      = trimspace(var.public_key)
}

resource "aws_instance" "host" {
  count                                = length(local.roles)
  ami                                  = data.aws_ami.ubuntu.id
  instance_type                        = local.instance_type
  placement_group                      = aws_placement_group.lab.name
  subnet_id                            = aws_subnet.lab.id
  associate_public_ip_address          = true
  key_name                             = aws_key_pair.lab.key_name
  vpc_security_group_ids               = [aws_security_group.lab["management"].id, aws_security_group.lab[count.index == 0 ? "server" : "worker"].id]
  instance_initiated_shutdown_behavior = "terminate"
  user_data                            = templatefile("${path.module}/bootstrap.sh", { shutdown_minutes = var.shutdown_minutes, link_test = var.link_test })
  user_data_replace_on_change          = true
  tags                                 = { Name = "siege-${local.roles[count.index]}" }
  metadata_options {
    http_tokens = "required"
  }
  root_block_device {
    encrypted             = true
    volume_type           = "gp3"
    delete_on_termination = true
  }
  depends_on = [aws_route.bootstrap, aws_vpc_security_group_egress_rule.packages]
}

output "lab" {
  value = {
    region          = local.region
    zone            = var.zone
    placement_group = aws_placement_group.lab.name
    instance_type   = local.instance_type
    ami             = data.aws_ami.ubuntu.id
    link_test       = var.link_test
    hosts = [for h in aws_instance.host : {
      id = h.id, private_ip = h.private_ip, public_ip = h.public_ip
    }]
  }
}
